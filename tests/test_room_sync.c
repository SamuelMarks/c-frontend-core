/**
 * @file test_room_sync.c
 * @brief Core JSON codec, `cdd-c` reflection, lifecycle, and offline outbox
 * coalescing unit tests for Phase 6 Room Offline-First Sync Engine
 * (`cfc/room_sync.h`).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include "test_room_sync_common.h"
/* clang-format on */

static CFC_NO_DISCARD c_abstract_http_error_t test_dll_malloc(size_t sz,
                                                              void **out_buf) {
  *out_buf = NULL;
  if (cfc_malloc(sz > 0u ? sz : 1u, out_buf) != CFC_OK) {
    return C_ABSTRACT_HTTP_ERR_NOMEM;
  }
  return C_ABSTRACT_HTTP_SUCCESS;
}

static CFC_NO_DISCARD c_abstract_http_error_t
test_dll_calloc_one(size_t sz, struct HttpResponse **out_res) {
  void *p;
  p = NULL;
  if (cfc_calloc(1u, sz > 0u ? sz : 1u, &p) != CFC_OK) {
    *out_res = NULL;
    return C_ABSTRACT_HTTP_ERR_NOMEM;
  }
  *out_res = (struct HttpResponse *)p;
  return C_ABSTRACT_HTTP_SUCCESS;
}

static CFC_NO_DISCARD c_abstract_http_error_t
test_free_dll_ptr_destroy(void *p, c_abstract_http_error_t prev_err) {
  cfc_error_e rc;
  rc = cfc_free_ptr(p);
  if (rc != CFC_OK && prev_err == C_ABSTRACT_HTTP_SUCCESS) {
    return C_ABSTRACT_HTTP_ERR_NOMEM;
  }
  return prev_err;
}

#ifdef CFC_NO_SIGNALS

/**
 * @brief Mock HTTP transport returning empty JSON array `[]` for no-signals
 * verification.
 */

static c_abstract_http_error_t
test_nosig_http_send(struct HttpTransportContext *transport,
                     const struct HttpRequest *req,
                     struct HttpResponse **out_res) {
  struct HttpResponse *res;
  static const char *k_empty = "[]";

  if (transport == NULL && req == NULL) {
    return C_ABSTRACT_HTTP_ERR_INVAL;
  }
  if (req == NULL || out_res == NULL) {
    return C_ABSTRACT_HTTP_ERR_INVAL;
  }
  res = NULL;
  if (test_dll_calloc_one(sizeof(struct HttpResponse), &res) !=
      C_ABSTRACT_HTTP_SUCCESS) {
    return C_ABSTRACT_HTTP_ERR_NOMEM;
  }
  if (http_response_init(res) != C_ABSTRACT_HTTP_SUCCESS) {
    return test_free_dll_ptr_destroy(res, C_ABSTRACT_HTTP_ERR_NOMEM);
  }
  res->status_code = (req->method == HTTP_POST) ? 201 : 200;
  if (req->method != HTTP_POST) {
    if (test_dll_malloc(3u, &res->body) != C_ABSTRACT_HTTP_SUCCESS) {
      c_abstract_http_error_t fr;
      fr = http_response_free(res);
      return test_free_dll_ptr_destroy(res, (fr == C_ABSTRACT_HTTP_SUCCESS)
                                                ? C_ABSTRACT_HTTP_ERR_NOMEM
                                                : fr);
    }
    memcpy(res->body, k_empty, 3u);
    res->body_len = 2u;
  }
  *out_res = res;
  return C_ABSTRACT_HTTP_SUCCESS;
}

/**
 * @brief Verifies Room Sync engine works cleanly and returns
 * `CFC_ERR_UNSUPPORTED` on signal getters when `CFC_ENABLE_SIGNALS=OFF`.
 */
TEST test_room_sync_without_signals(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  cfc_signal_t *sig;
  int32_t row_id;
  size_t pending;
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

  memset(&client, 0, sizeof(client));
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS, http_client_init(&client));
  client.send = test_nosig_http_send;

  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/items";

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  sig = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_is_syncing_signal(sync, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_sync_get_is_syncing_signal(sync, &sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_pending_dirty_count_signal(sync, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_sync_get_pending_dirty_count_signal(sync, &sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_last_sync_error_signal(sync, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_sync_get_last_sync_error_signal(sync, &sig));

  row_id = 11;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &row_id));
  pending = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_pending_count(sync, &pending));
  ASSERT_EQ(1u, pending);

  ASSERT_EQ(CFC_OK, cfc_room_sync_run(sync));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_pending_count(sync, &pending));
  ASSERT_EQ(0u, pending);

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

/** @brief Room sync suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(room_sync_suite) { RUN_TEST(test_room_sync_without_signals); }

#else /* !CFC_NO_SIGNALS */

/* ========================================================================== */
/* Test Entities & Schemas                                                    */
/* ========================================================================== */

const c_orm_column_meta_t g_sync_task_cols[4] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(sync_task_t, id), true,
                        false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("title", C_ORM_TYPE_STRING,
                        offsetof(sync_task_t, title), false, true, NULL, false,
                        false),
    C_ORM_DEFINE_COLUMN("done", C_ORM_TYPE_BOOL, offsetof(sync_task_t, done),
                        false, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("updated_at", C_ORM_TYPE_INT64,
                        offsetof(sync_task_t, updated_at), false, false, NULL,
                        false, false)};

const c_orm_table_meta_t g_sync_task_meta = C_ORM_DEFINE_MODEL(
    "tasks", g_sync_task_cols, 4u, sizeof(sync_task_t),
    "SELECT id, title, done, updated_at FROM tasks ORDER BY id ASC",
    "SELECT id, title, done, updated_at FROM tasks WHERE id = ?",
    "INSERT INTO tasks (id, title, done, updated_at) VALUES (?, ?, ?, ?)",
    "UPDATE tasks SET id = ?, title = ?, done = ?, updated_at = ? WHERE id = ?",
    "DELETE FROM tasks WHERE id = ?",
    "SELECT id, title, done, updated_at FROM tasks WHERE id = ?", false, 0u, 0u,
    NULL, 0u);

const char *k_tasks_ddl =
    "CREATE TABLE tasks (id INTEGER PRIMARY KEY, title TEXT, "
    "done INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL DEFAULT 0);";

static const c_orm_column_meta_t g_sync_note_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_STRING, offsetof(sync_note_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("body", C_ORM_TYPE_STRING, offsetof(sync_note_t, body),
                        false, true, NULL, false, false),
    C_ORM_DEFINE_COLUMN("updated_at", C_ORM_TYPE_INT32,
                        offsetof(sync_note_t, updated_at), false, false, NULL,
                        false, false)};

const c_orm_table_meta_t g_sync_note_meta = C_ORM_DEFINE_MODEL(
    "notes", g_sync_note_cols, 3u, sizeof(sync_note_t),
    "SELECT id, body, updated_at FROM notes ORDER BY id ASC",
    "SELECT id, body, updated_at FROM notes WHERE id = ?",
    "INSERT INTO notes (id, body, updated_at) VALUES (?, ?, ?)",
    "UPDATE notes SET id = ?, body = ?, updated_at = ? WHERE id = ?",
    "DELETE FROM notes WHERE id = ?",
    "SELECT id, body, updated_at FROM notes WHERE id = ?", false, 0u, 0u, NULL,
    0u);

const char *k_notes_ddl = "CREATE TABLE notes (id TEXT PRIMARY KEY, body TEXT, "
                          "updated_at INTEGER NOT NULL DEFAULT 0);";

static const c_orm_column_meta_t g_all_types_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(json_all_types_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("big", C_ORM_TYPE_INT64,
                        offsetof(json_all_types_t, big), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("ratio", C_ORM_TYPE_FLOAT,
                        offsetof(json_all_types_t, ratio), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("score", C_ORM_TYPE_DOUBLE,
                        offsetof(json_all_types_t, score), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("active", C_ORM_TYPE_BOOL,
                        offsetof(json_all_types_t, active), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("label", C_ORM_TYPE_STRING,
                        offsetof(json_all_types_t, label), false, true, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("nullable_num", C_ORM_TYPE_INT32,
                        offsetof(json_all_types_t, nullable_num), false, true,
                        NULL, false, false)};

const c_orm_table_meta_t g_all_types_meta = C_ORM_DEFINE_MODEL(
    "all_types", g_all_types_cols, 7u, sizeof(json_all_types_t), "", "", "", "",
    "", "", false, 0u, 0u, NULL, 0u);

/* ========================================================================== */
/* Mock Clock, Custom Codec, Reflection Descriptor & Mock HttpClient          */
/* ========================================================================== */

int64_t g_fake_clock_now = (int64_t)1700000000;
cfc_error_e g_fake_clock_err = CFC_OK;
struct CmpProgressBinding *g_cancel_prog_on_clock = NULL;
int g_cancel_clock_countdown = -1;

CFC_NO_DISCARD cfc_error_e test_clock_cb(void *userdata, int64_t *out_epoch) {
  int64_t *custom_ptr;
  if (g_cancel_prog_on_clock != NULL && g_cancel_clock_countdown >= 0) {
    if (g_cancel_clock_countdown == 0) {
      g_cancel_prog_on_clock->cancel_requested = 1;
      g_cancel_prog_on_clock = NULL;
      g_cancel_clock_countdown = -1;
    } else {
      g_cancel_clock_countdown -= 1;
    }
  }
  if (g_fake_clock_err != CFC_OK) {
    return g_fake_clock_err;
  }
  custom_ptr = (int64_t *)userdata;
  *out_epoch = (custom_ptr != NULL) ? *custom_ptr : g_fake_clock_now;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e custom_task_to_json(const void *entity,
                                               void *userdata,
                                               char **out_json) {
  const sync_task_t *t;
  custom_codec_ctx_t *ctx;
  char buf[256];
  cfc_error_e rc;

  t = (const sync_task_t *)entity;
  ctx = (custom_codec_ctx_t *)userdata;
  if (ctx != NULL && ctx->to_err != CFC_OK) {
    return ctx->to_err;
  }
  if (ctx != NULL && ctx->return_null_str == CFC_TRUE) {
    *out_json = NULL;
    return CFC_OK;
  }
  rc = cfc_sprintf_s(
      buf, sizeof(buf),
      "{\"id\":%d,\"title\":\"%s\",\"done\":%s,\"updated_at\":" CFC_INT64_FMT
      "}",
      (int)t->id, (t->title != NULL) ? t->title : "",
      (t->done != 0) ? "true" : "false", CFC_CAST_INT64(t->updated_at));
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_strdup(NULL, buf, out_json);
}

CFC_NO_DISCARD cfc_error_e custom_task_from_json(const char *json_str,
                                                 void *userdata,
                                                 void *out_entity) {
  custom_codec_ctx_t *ctx;
  ctx = (custom_codec_ctx_t *)userdata;
  if (ctx != NULL && ctx->from_err != CFC_OK) {
    return ctx->from_err;
  }
  return cfc_room_json_entity_from_string(&g_sync_task_meta, NULL, json_str,
                                          out_entity);
}

static CFC_NO_DISCARD cfc_error_e custom_task_free_json(char *json_str,
                                                        void *userdata) {
  custom_codec_ctx_t *ctx;
  void *raw;
  cfc_error_e rc;
  ctx = (custom_codec_ctx_t *)userdata;
  if (ctx != NULL) {
    ctx->free_calls += 1;
  }
  raw = (void *)json_str;
  rc = cfc_free(&raw);
  if (ctx != NULL && ctx->free_err != CFC_OK) {
    return ctx->free_err;
  }
  return rc;
}

/** @brief Initializes a `struct cdd_type_info` descriptor for `sync_task_t`. */
CFC_NO_DISCARD cfc_error_e init_task_reflect_type(struct cdd_field_info *fields,
                                                  struct cdd_type_info *tinfo) {
  memset(fields, 0, sizeof(struct cdd_field_info) * 4u);
  fields[0].name = "id";
  fields[0].wire_name = "id";
  fields[0].de_wire_name = "id";
  fields[0].kind = CDD_FIELD_KIND_INTEGER;
  fields[0].offset = offsetof(sync_task_t, id);
  fields[0].size = sizeof(int32_t);
  fields[0].required = 1;

  fields[1].name = "title";
  fields[1].wire_name = "title";
  fields[1].de_wire_name = "title";
  fields[1].kind = CDD_FIELD_KIND_STRING;
  fields[1].offset = offsetof(sync_task_t, title);
  fields[1].size = sizeof(char *);
  fields[1].is_pointer = 1;
  fields[1].is_nullable = 1;

  fields[2].name = "done";
  fields[2].wire_name = "done";
  fields[2].de_wire_name = "done";
  fields[2].kind = CDD_FIELD_KIND_BOOLEAN;
  fields[2].offset = offsetof(sync_task_t, done);
  fields[2].size = sizeof(bool);

  fields[3].name = "updated_at";
  fields[3].wire_name = "updated_at";
  fields[3].de_wire_name = "updated_at";
  fields[3].kind = CDD_FIELD_KIND_INTEGER;
  fields[3].offset = offsetof(sync_task_t, updated_at);
  fields[3].size = sizeof(int64_t);

  memset(tinfo, 0, sizeof(*tinfo));
  tinfo->name = "sync_task";
  tinfo->size = sizeof(sync_task_t);
  tinfo->fields = fields;
  tinfo->n_fields = 4u;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e copy_opt_header(
    const struct HttpHeaders *hdrs, const char *key, char *dst, size_t cap) {
  const char *val;
  c_abstract_http_error_t hrc;
  val = NULL;
  dst[0] = '\0';
  hrc = http_headers_get(hdrs, key, &val);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return (cfc_error_e)((int)CFC_OK + ((int)hrc * 0));
  }
  if (val != NULL) {
    size_t n;
    n = strlen(val);
    if (n >= cap) {
      n = cap - 1u;
    }
    memcpy(dst, val, n);
    dst[n] = '\0';
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e
peek_syncing_flag_destroy(cfc_room_sync_t *s, cfc_bool_e *out_flag) {
  cfc_signal_t *sync_sig;
  cfc_error_e rc;
  *out_flag = CFC_FALSE;
  sync_sig = NULL;
  rc = cfc_room_sync_get_is_syncing_signal(s, &sync_sig);
  if (rc != CFC_OK) {
    return (rc == CFC_ERR_UNSUPPORTED)
               ? (cfc_error_e)((int)rc - (int)CFC_ERR_UNSUPPORTED)
               : rc;
  }
  return cfc_signal_bool_get(sync_sig, out_flag);
}

static c_abstract_http_error_t
mock_http_send(struct HttpTransportContext *transport,
               const struct HttpRequest *req, struct HttpResponse **out_res) {
  mock_http_ctx_t *ctx;
  const mock_http_step_t *step;
  mock_http_recorded_t *rec;
  struct HttpResponse *res;
  c_abstract_http_error_t hrc;
  cfc_error_e crc;
  size_t idx;
  size_t n;

  if (transport == NULL || req == NULL || out_res == NULL) {
    return C_ABSTRACT_HTTP_ERR_INVAL;
  }
  ctx = (mock_http_ctx_t *)(void *)transport;
  idx = ctx->call_index;
  ctx->call_index += 1u;

  if (idx < 16u) {
    rec = &ctx->recorded[idx];
    memset(rec, 0, sizeof(*rec));
    rec->method = req->method;
    if (req->url != NULL) {
      n = strlen(req->url);
      if (n >= sizeof(rec->url)) {
        n = sizeof(rec->url) - 1u;
      }
      memcpy(rec->url, req->url, n);
      rec->url[n] = '\0';
    }
    crc = copy_opt_header(&req->headers, "Authorization", rec->auth,
                          sizeof(rec->auth));
    if (crc != CFC_OK) {
      return (c_abstract_http_error_t)((int)C_ABSTRACT_HTTP_ERR_INVAL +
                                       ((int)crc * 0));
    }
    crc = copy_opt_header(&req->headers, "If-Match", rec->if_match,
                          sizeof(rec->if_match));
    if (crc != CFC_OK) {
      return (c_abstract_http_error_t)((int)C_ABSTRACT_HTTP_ERR_INVAL +
                                       ((int)crc * 0));
    }
    crc = copy_opt_header(&req->headers, "If-None-Match", rec->if_none_match,
                          sizeof(rec->if_none_match));
    if (crc != CFC_OK) {
      return (c_abstract_http_error_t)((int)C_ABSTRACT_HTTP_ERR_INVAL +
                                       ((int)crc * 0));
    }
    crc = copy_opt_header(&req->headers, "X-Force-Overwrite",
                          rec->force_overwrite, sizeof(rec->force_overwrite));
    if (crc != CFC_OK) {
      return (c_abstract_http_error_t)((int)C_ABSTRACT_HTTP_ERR_INVAL +
                                       ((int)crc * 0));
    }
    if (req->body != NULL && req->body_len > 0u) {
      n = req->body_len;
      if (n >= sizeof(rec->body)) {
        n = sizeof(rec->body) - 1u;
      }
      memcpy(rec->body, req->body, n);
      rec->body[n] = '\0';
    }
    if (ctx->inspect_sync != NULL) {
      crc = peek_syncing_flag_destroy(ctx->inspect_sync, &rec->was_syncing);
      if (crc != CFC_OK) {
        return (c_abstract_http_error_t)((int)C_ABSTRACT_HTTP_ERR_INVAL +
                                         ((int)crc * 0));
      }
    }
  }

  if (idx >= ctx->step_count) {
    return C_ABSTRACT_HTTP_ERR_IO;
  }
  step = &ctx->steps[idx];
  if (step->trigger_cancel_after == CFC_TRUE && ctx->progress != NULL) {
    ctx->progress->cancel_requested = 1;
  }
  if (step->transport_rc != C_ABSTRACT_HTTP_SUCCESS) {
    return step->transport_rc;
  }
  if (step->return_null_res == CFC_TRUE) {
    *out_res = NULL;
    return C_ABSTRACT_HTTP_SUCCESS;
  }

  res = NULL;
  hrc = test_dll_calloc_one(sizeof(struct HttpResponse), &res);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return hrc;
  }
  hrc = http_response_init(res);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return test_free_dll_ptr_destroy(res, hrc);
  }
  res->status_code = step->status_code;
  if (step->etag != NULL) {
    hrc = http_headers_add(&res->headers, "ETag", step->etag);
    if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
      c_abstract_http_error_t fr;
      fr = http_response_free(res);
      return test_free_dll_ptr_destroy(
          res, (fr == C_ABSTRACT_HTTP_SUCCESS) ? hrc : fr);
    }
  }
  if (step->body != NULL) {
    n = strlen(step->body);
    hrc = test_dll_malloc(n + 1u, &res->body);
    if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
      c_abstract_http_error_t fr;
      fr = http_response_free(res);
      return test_free_dll_ptr_destroy(
          res, (fr == C_ABSTRACT_HTTP_SUCCESS) ? hrc : fr);
    }
    memcpy(res->body, step->body, n + 1u);
    res->body_len = n;
  }
  *out_res = res;
  return C_ABSTRACT_HTTP_SUCCESS;
}

CFC_NO_DISCARD cfc_error_e init_mock_http(struct HttpClient *client,
                                          mock_http_ctx_t *ctx) {
  c_abstract_http_error_t hrc;
  memset(client, 0, sizeof(*client));
  memset(ctx, 0, sizeof(*ctx));
  hrc = http_client_init(client);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return (cfc_error_e)((int)CFC_ERR_IO + ((int)hrc * 0));
  }
  client->config.retry_count = 0;
  client->send = mock_http_send;
  client->transport = (struct HttpTransportContext *)(void *)ctx;
  return CFC_OK;
}

/* ========================================================================== */
/* Suite 1: room_sync_json.c Serialization, Hydration, Merge-Patch & Arrays   */
/* ========================================================================== */

TEST test_room_json_meta_all_types_and_errors(void) {
  json_all_types_t src;
  json_all_types_t dst;
  char *json_str;
  c_orm_column_meta_t bad_col;
  c_orm_table_meta_t bad_meta;
  c_orm_table_meta_t empty_meta;
  struct fixed_char_row {
    int32_t id;
    char code[8];
  } frow;
  c_orm_column_meta_t fcols[2];
  c_orm_table_meta_t fmeta;

  /* Argument validation */
  memset(&src, 0, sizeof(src));
  memset(&dst, 0, sizeof(dst));
  json_str = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_to_string(
                               &g_all_types_meta, NULL, NULL, &src, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_to_string(
                               &g_all_types_meta, NULL, NULL, NULL, &json_str));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_json_entity_to_string(NULL, NULL, NULL, &src, &json_str));
  memset(&empty_meta, 0, sizeof(empty_meta));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_to_string(
                               &empty_meta, NULL, NULL, &src, &json_str));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_from_string(&g_all_types_meta,
                                                            NULL, NULL, &dst));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_from_string(&g_all_types_meta,
                                                            NULL, "{}", NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_json_entity_from_string(NULL, NULL, "{}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                               &g_all_types_meta, NULL, "{invalid", &dst));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                               &g_all_types_meta, NULL, "[1,2,3]", &dst));

  /* Round-trip all scalar types + non-null string */
  {
    int32_t seven_val;
    seven_val = 7;
    memset(&src, 0, sizeof(src));
    src.id = 42;
    src.big = ((int64_t)900000L) * ((int64_t)10000L);
    src.ratio = 1.5f;
    src.score = 99.25;
    src.active = true;
    src.label = (char *)(size_t)("alpha");
    src.nullable_num = &seven_val;

    ASSERT_EQ_FMT((int)CFC_OK,
                  (int)cfc_room_json_entity_to_string(&g_all_types_meta, NULL,
                                                      NULL, &src, &json_str),
                  "%d");
  }
  ASSERT(json_str != NULL);

  memset(&dst, 0, sizeof(dst));
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_from_string(&g_all_types_meta, NULL,
                                                     json_str, &dst));
  ASSERT_EQ(42, dst.id);
  ASSERT_EQ(src.big, dst.big);
  ASSERT(dst.ratio > 1.49f && dst.ratio < 1.51f);
  ASSERT(dst.score > 99.24 && dst.score < 99.26);
  ASSERT_EQ(1, (int)dst.active);
  ASSERT(dst.label != NULL);
  ASSERT_STR_EQ("alpha", dst.label);
  ASSERT(dst.nullable_num != NULL);
  ASSERT_EQ(7, *dst.nullable_num);
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));

  /* Serialize NULL string & NULL scalar (`CDD_C_VARIANT_TYPE_NULL`) and active
   * == 0 */
  src.active = false;
  src.label = NULL;
  src.nullable_num = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_to_string(&g_all_types_meta, NULL,
                                                   NULL, &src, &json_str));
  ASSERT(strstr(json_str, "\"label\":null") != NULL);
  ASSERT(strstr(json_str, "\"nullable_num\":null") != NULL);
  ASSERT(strstr(json_str, "\"active\":false") != NULL);
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));

  /* Merge-patch: numeric boolean (1 & 0) + nullifying string + nullable int */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_merge_patch(&g_all_types_meta,
                                                            NULL, NULL, "{}"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_merge_patch(&g_all_types_meta,
                                                            NULL, &dst, NULL));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_merge_patch(
                               &g_all_types_meta, NULL, &dst, "{bad"));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_merge_patch(
                               &g_all_types_meta, NULL, &dst, "[1,2,3]"));
  /* Failed merge_patch preserves pre-existing dst.label ("alpha") */
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_merge_patch(&g_all_types_meta, NULL, &dst,
                                             "{\"score\":\"bad\"}"));
  ASSERT_STR_EQ("alpha", dst.label);
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_merge_patch(
                        &g_all_types_meta, NULL, &dst,
                        "{\"active\":0,\"label\":null,\"nullable_num\":null}"));
  ASSERT_EQ(0, (int)dst.active);
  ASSERT(dst.label == NULL);
  ASSERT(dst.nullable_num == NULL);
  ASSERT_EQ(42, dst.id);
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_merge_patch(&g_all_types_meta, NULL,
                                                     &dst, "{\"active\":1}"));
  ASSERT_EQ(1, (int)dst.active);
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_merge_patch(
                        &g_all_types_meta, NULL, &dst, "{\"active\":false}"));
  ASSERT_EQ(0, (int)dst.active);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_all_types_meta, &dst));

  /* Type mismatch & partial-hydration errors during meta hydration clean up any
   * earlier allocated string/nullable columns on out_entity! */
  memset(&dst, 0, sizeof(dst));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(
                &g_all_types_meta, NULL,
                "{\"label\":\"allocated_first\",\"nullable_num\":\"bad_num\"}",
                &dst));
  ASSERT(dst.label == NULL);
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(
                &g_all_types_meta, NULL,
                "{\"label\":null,\"nullable_num\":\"bad_num\"}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                               &g_all_types_meta, NULL,
                               "{\"nullable_num\":\"bad_num\"}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                               &g_all_types_meta, NULL, "{\"id\":null}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(&g_all_types_meta, NULL,
                                             "{\"id\":\"bad\"}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(&g_all_types_meta, NULL,
                                             "{\"score\":\"bad\"}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(&g_all_types_meta, NULL,
                                             "{\"active\":\"bad\"}", &dst));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(&g_all_types_meta, NULL,
                                             "{\"label\":123}", &dst));

  /* CHAR_FIXED column support */
  memset(fcols, 0, sizeof(fcols));
  fcols[0].name = "id";
  fcols[0].type = C_ORM_TYPE_INT32;
  fcols[0].offset = offsetof(struct fixed_char_row, id);
  fcols[0].is_pk = true;
  fcols[1].name = "code";
  fcols[1].type = C_ORM_TYPE_CHAR_FIXED;
  fcols[1].offset = offsetof(struct fixed_char_row, code);
  fcols[1].fixed_length = 7u;
  fcols[1].is_nullable = false;
  memset(&fmeta, 0, sizeof(fmeta));
  fmeta.name = "codes";
  fmeta.columns = fcols;
  fmeta.num_columns = 2u;
  fmeta.struct_size = sizeof(frow);
  memset(&frow, 0, sizeof(frow));
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_from_string(
                        &fmeta, NULL, "{\"id\":1,\"code\":\"NZD\"}", &frow));
  ASSERT_EQ(CFC_OK, cfc_room_json_entity_from_string(&fmeta, NULL,
                                                     "{\"code\":null}", &frow));
  /* Nullable CHAR_FIXED and nullable INT32 at index 0 followed by failing
   * column at index 1 (covers rollback branches without leaking boxed int32) */
  {
    c_orm_column_meta_t rev_fcols[2];
    c_orm_table_meta_t rev_fmeta;
    c_orm_column_meta_t nnum_cols[2];
    c_orm_table_meta_t nnum_meta;

    rev_fcols[0] = fcols[1];
    rev_fcols[0].is_nullable = true;
    rev_fcols[1] = fcols[0];
    rev_fmeta = fmeta;
    rev_fmeta.columns = rev_fcols;
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                                 &rev_fmeta, NULL,
                                 "{\"code\":\"NZD\",\"id\":\"bad\"}", &frow));

    nnum_cols[0] = g_all_types_cols[6];
    nnum_cols[1] = g_all_types_cols[0];
    nnum_meta = g_all_types_meta;
    nnum_meta.columns = nnum_cols;
    nnum_meta.num_columns = 2u;
    memset(&dst, 0, sizeof(dst));
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                                 &nnum_meta, NULL,
                                 "{\"nullable_num\":7,\"id\":\"bad\"}", &dst));
    ASSERT(dst.nullable_num == NULL);
  }

  /* Unsupported column type (`C_ORM_TYPE_BLOB` / `C_ORM_TYPE_UNKNOWN`) */
  memset(&bad_col, 0, sizeof(bad_col));
  bad_col.name = "raw";
  bad_col.type = C_ORM_TYPE_BLOB;
  bad_col.offset = 0u;
  bad_col.is_nullable = true;
  memset(&bad_meta, 0, sizeof(bad_meta));
  bad_meta.name = "blobs";
  bad_meta.columns = &bad_col;
  bad_meta.num_columns = 1u;
  bad_meta.struct_size = sizeof(void *);
  {
    c_orm_blob_t blob_val;
    unsigned char byte_val;
    byte_val = 0xAAu;
    blob_val.data = &byte_val;
    blob_val.size = 1u;
    ASSERT_EQ(CFC_ERR_UNSUPPORTED,
              cfc_room_json_entity_to_string(&bad_meta, NULL, NULL, &blob_val,
                                             &json_str));
    ASSERT_EQ(CFC_ERR_UNSUPPORTED,
              cfc_room_json_entity_from_string(&bad_meta, NULL,
                                               "{\"raw\":\"ff\"}", &blob_val));
  }

  PASS();
}

TEST test_room_json_codecs_reflection_and_collections(void) {
  struct cdd_field_info rfields[4];
  struct cdd_type_info rtype;
  cfc_room_json_codec_t codec;
  custom_codec_ctx_t cctx;
  sync_task_t t1;
  sync_task_t t2;
  char *json_str;
  cfc_room_array_t arr;
  char *cursor;

  ASSERT_EQ(CFC_OK, init_task_reflect_type(rfields, &rtype));

  /* 1. Reflection codec: to_string, from_string, merge_patch, parse_collection
   */
  memset(&codec, 0, sizeof(codec));
  codec.reflect_type = &rtype;

  memset(&t1, 0, sizeof(t1));
  t1.id = 9;
  t1.title = (char *)(size_t)("Reflect Task");
  t1.done = 1;
  t1.updated_at = (int64_t)1000;

  json_str = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  ASSERT(json_str != NULL);

  memset(&t2, 0, sizeof(t2));
  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_from_string(NULL, &codec, json_str, &t2));
  ASSERT_EQ(9, t2.id);
  ASSERT(t2.title != NULL);
  ASSERT_STR_EQ("Reflect Task", t2.title);
  ASSERT_EQ(1, t2.done);
  ASSERT_EQ((int64_t)1000, t2.updated_at);
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));

  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_merge_patch(
                NULL, &codec, &t2, "{\"title\":\"Patched\",\"done\":false}"));
  ASSERT_STR_EQ("Patched", t2.title);
  ASSERT_EQ(0, t2.done);
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_merge_patch(NULL, &codec, &t2, "{bad"));
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                               NULL, &codec, "{\"id\":\"not_an_int\"}", &t2));
  ASSERT_EQ(CFC_OK, cfc_free_ptr(t2.title));
  t2.title = NULL;

  /* 2. Custom to_json_fn / from_json_fn / free_json_fn */
  memset(&cctx, 0, sizeof(cctx));
  memset(&codec, 0, sizeof(codec));
  codec.to_json_fn = custom_task_to_json;
  codec.from_json_fn = custom_task_from_json;
  codec.userdata = &cctx;

  /* Default free_json_fn == NULL path */
  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  memset(&t2, 0, sizeof(t2));
  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_from_string(NULL, &codec, json_str, &t2));
  ASSERT_STR_EQ("Reflect Task", t2.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &t2));
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));

  /* Custom free_json_fn success & error + to_json errors */
  codec.free_json_fn = custom_task_free_json;
  ASSERT_EQ(CFC_OK,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  ASSERT_EQ(1, cctx.free_calls);
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));

  cctx.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  ASSERT_EQ(CFC_OK, cfc_free_ptr(json_str));
  cctx.free_err = CFC_OK;

  cctx.return_null_str = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  cctx.return_null_str = CFC_FALSE;

  cctx.to_err = CFC_ERR_UNSUPPORTED;
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_json_entity_to_string(NULL, &codec, NULL, &t1, &json_str));
  cctx.to_err = CFC_OK;

  cctx.from_err = CFC_ERR_PARSE;
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_entity_from_string(NULL, &codec, "{}", &t2));
  cctx.from_err = CFC_OK;

  /* 3. Collection parsing: bare array, envelope, cursors, errors & cleanup */
  memset(&arr, 0, sizeof(arr));
  cursor = (char *)(size_t)("sentinel");
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL, "[]",
                                           NULL, &cursor));
  ASSERT(cursor == NULL);
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_json_parse_collection(NULL, NULL, NULL, "[]", &arr, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL, NULL,
                                           &arr, NULL));

  /* Invalid JSON, primitive root, missing items, bad next_cursor */
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                           "{bad", &arr, &cursor));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL, "123",
                                           &arr, &cursor));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL, "{}",
                                           &arr, &cursor));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                           "{\"items\":123}", &arr, &cursor));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                           "{\"items\":[],\"next_cursor\":99}",
                                           &arr, &cursor));

  /* Empty array & null/empty cursor */
  ASSERT_EQ(CFC_OK, cfc_room_json_parse_collection(
                        &g_sync_task_meta, NULL, NULL,
                        "{\"items\":[],\"next_cursor\":null}", &arr, &cursor));
  ASSERT_EQ(0u, arr.length);
  ASSERT(cursor == NULL);

  ASSERT_EQ(CFC_OK, cfc_room_json_parse_collection(
                        &g_sync_task_meta, NULL, NULL,
                        "{\"items\":[],\"next_cursor\":\"\"}", &arr, &cursor));
  ASSERT(cursor == NULL);

  /* Envelope with custom from_json_fn + valid next_cursor */
  ASSERT_EQ(
      CFC_OK,
      cfc_room_json_parse_collection(
          &g_sync_task_meta, &codec, NULL,
          "{\"items\":[{\"id\":1,\"title\":\"A\",\"done\":false,\"updated_at\":"
          "10},{\"id\":2,\"title\":\"B\",\"done\":true,\"updated_at\":20}],"
          "\"next_cursor\":\"cur_2\"}",
          &arr, &cursor));
  ASSERT_EQ(2u, arr.length);
  ASSERT(cursor != NULL);
  ASSERT_STR_EQ("cur_2", cursor);
  ASSERT_STR_EQ("A", ((sync_task_t *)arr.data)[0].title);
  ASSERT_STR_EQ("B", ((sync_task_t *)arr.data)[1].title);
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_sync_task_meta, &arr));
  ASSERT_EQ(CFC_OK, cfc_free_ptr(cursor));

  /* Partial hydration failure cleans up element 0 AND next_cursor! */
  ASSERT_EQ(
      CFC_ERR_PARSE,
      cfc_room_json_parse_collection(
          &g_sync_task_meta, NULL, NULL,
          "{\"items\":[{\"id\":1,\"title\":\"Valid\"},123],\"next_cursor\":"
          "\"cur_fail\"}",
          &arr, &cursor));
  ASSERT(cursor == NULL);
  ASSERT(arr.data == NULL);

  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(
                &g_sync_task_meta, NULL, NULL,
                "{\"items\":[{\"id\":1,\"title\":\"Valid\"},{\"id\":\"bad\"}],"
                "\"next_cursor\":\"cur_fail2\"}",
                &arr, &cursor));
  ASSERT(cursor == NULL);
  ASSERT(arr.data == NULL);

  PASS();
}

/* ========================================================================== */
/* Suite 2: Outbox Coalescing, Batch Hooks, String PKs & Metadata Inspection  */
/* ========================================================================== */

TEST test_room_sync_lifecycle_and_outbox_coalescing(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *task_dao;
  cfc_room_dao_t *note_dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_t *dup_sync;
  cfc_room_sync_t *note_sync;
  cfc_room_sync_config_t cfg;
  cfc_room_sync_state_e st;
  cfc_room_sync_outbox_entry_t entry;
  struct HttpClient dummy_http;
  cfc_signal_t *pend_sig;
  int32_t pend_sig_val;
  size_t pend_cnt;
  sync_task_t t;
  sync_note_t notes[2];
  char cur_buf[32];
  char etag_buf[32];
  int64_t synced_at;
  c_orm_column_meta_t nopk_col;
  c_orm_table_meta_t nopk_meta;
  cfc_room_dao_t *nopk_dao;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_notes_ddl));

  task_dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &task_dao));

  /* Validation checks on create/destroy */
  memset(&cfg, 0, sizeof(cfg));
  sync = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(task_dao, &cfg, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(NULL, &cfg, &sync));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(task_dao, NULL, &sync));

  memset(&dummy_http, 0, sizeof(dummy_http));
  cfg.http_client = &dummy_http;
  cfg.collection_url = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(task_dao, &cfg, &sync));
  cfg.collection_url = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(task_dao, &cfg, &sync));

  cfg.http_client = NULL;
  cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
  cfg.conflict_resolver_fn = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(task_dao, &cfg, &sync));
  cfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;

  /* Table without PK column rejected */
  memset(&nopk_col, 0, sizeof(nopk_col));
  nopk_col.name = "val";
  nopk_col.type = C_ORM_TYPE_INT32;
  nopk_col.is_pk = false;
  memset(&nopk_meta, 0, sizeof(nopk_meta));
  nopk_meta.name = "nopk";
  nopk_meta.columns = &nopk_col;
  nopk_meta.num_columns = 1u;
  nopk_meta.struct_size = sizeof(int32_t);
  nopk_dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &nopk_meta, &nopk_dao));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(nopk_dao, &cfg, &sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&nopk_dao));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_destroy(NULL));
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

  /* Seed clean row id=10 BEFORE attaching sync */
  memset(&t, 0, sizeof(t));
  t.id = 10;
  t.title = (char *)(size_t)("Seeded Clean");
  t.done = 0;
  t.updated_at = (int64_t)100;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(task_dao, &t));

  /* Attach sync engine (offline mode without http_client initially) */
  cfg.clock_fn = test_clock_cb;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(task_dao, &cfg, &sync));
  dup_sync = NULL;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_sync_create(task_dao, &cfg, &dup_sync));

  /* Push/pull/run without http_client/collection_url returns CFC_ERR_INVAL */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_pull(sync));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_run(sync));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_pull(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_run(NULL));

  pend_sig = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_room_sync_get_pending_dirty_count_signal(sync, &pend_sig));
  pend_sig_val = -1;
  ASSERT_EQ(CFC_OK, cfc_signal_int32_get(pend_sig, &pend_sig_val));
  ASSERT_EQ(0, pend_sig_val);

  /* Inspection parameter validation */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_record_created(NULL, "1"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_record_created(sync, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_record_updated(sync, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_record_deleted(sync, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_set_base_etag(NULL, "1", "e"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_set_base_etag(sync, "", "e"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_row_state(sync, "1", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_row_state(sync, "", &st));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_outbox_entry(sync, "1", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_outbox_entry(sync, "", &entry));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_pending_count(sync, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_pending_count(NULL, &pend_cnt));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_cursor(sync, cur_buf, 0u, NULL, 0u, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_cursor(sync, NULL, 0u, etag_buf, 0u, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_cursor(NULL, cur_buf, 8u, NULL, 0u, NULL));

  /* Initial cursor is empty */
  synced_at = 99;
  ASSERT_EQ(CFC_OK,
            cfc_room_sync_get_cursor(sync, cur_buf, sizeof(cur_buf), etag_buf,
                                     sizeof(etag_buf), &synced_at));
  ASSERT_STR_EQ("", cur_buf);
  ASSERT_STR_EQ("", etag_buf);
  ASSERT_EQ((int64_t)0, synced_at);

  /* Coalescing rule 1 & 2: LOCAL_CREATED + update -> LOCAL_CREATED;
   * LOCAL_CREATED + delete -> removed from outbox immediately! */
  t.id = 1;
  t.title = (char *)(size_t)("Draft");
  t.done = 0;
  t.updated_at = (int64_t)200;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(task_dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_CREATED, st);
  ASSERT_EQ(CFC_OK, cfc_signal_int32_get(pend_sig, &pend_sig_val));
  ASSERT_EQ(1, pend_sig_val);

  t.title = (char *)(size_t)("Draft Edited");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(task_dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_CREATED, st);

  ASSERT_EQ(CFC_OK, cfc_room_dao_delete(task_dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_room_sync_get_outbox_entry(sync, "1", &entry));
  ASSERT_EQ(CFC_OK, cfc_signal_int32_get(pend_sig, &pend_sig_val));
  ASSERT_EQ(0, pend_sig_val);

  /* Coalescing rule 3 & 4: CLEAN (with base_etag) + update -> LOCAL_UPDATED;
   * LOCAL_UPDATED + delete_by_id_int32 -> LOCAL_DELETED;
   * LOCAL_DELETED + upsert -> LOCAL_UPDATED! */
  ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "10", "\"etag-10\""));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "10", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  t.id = 10;
  t.title = (char *)(size_t)("Updated Clean");
  t.done = 1;
  t.updated_at = (int64_t)300;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(task_dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "10", &entry));
  ASSERT_EQ(CFC_SYNC_LOCAL_UPDATED, entry.sync_state);
  ASSERT_STR_EQ("\"etag-10\"", entry.base_etag);

  /* Update base_etag on already-dirty row and clear with "" */
  ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "10", "\"etag-10b\""));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "10", &entry));
  ASSERT_STR_EQ("\"etag-10b\"", entry.base_etag);

  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(task_dao, 10));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "10", &entry));
  ASSERT_EQ(CFC_SYNC_LOCAL_DELETED, entry.sync_state);
  ASSERT_STR_EQ("\"etag-10b\"", entry.base_etag);

  /* Re-creating a tombstone PK coalesces to LOCAL_UPDATED */
  ASSERT_EQ(CFC_OK, cfc_room_dao_upsert(task_dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "10", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_UPDATED, st);

  ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "10", ""));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "10", &entry));
  ASSERT_STR_EQ("", entry.base_etag);

  /* String-PK DAO: insert_batch, upsert_batch, delete_by_id_string, delete_all
   */
  note_dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_note_meta, &note_dao));

  /* Seed one clean note "n0" prior to attaching note_sync */
  notes[0].id = (char *)(size_t)("n0");
  notes[0].body = (char *)(size_t)("Clean Note");
  notes[0].updated_at = 10;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(note_dao, &notes[0]));

  note_sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(note_dao, &cfg, &note_sync));

  notes[0].id = (char *)(size_t)("n1");
  notes[0].body = (char *)(size_t)("Batch 1");
  notes[0].updated_at = 20;
  notes[1].id = (char *)(size_t)("n2");
  notes[1].body = (char *)(size_t)("Batch 2");
  notes[1].updated_at = 30;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert_batch(note_dao, notes, 2u, 0u));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_pending_count(note_sync, &pend_cnt));
  ASSERT_EQ(2u, pend_cnt);

  notes[0].body = (char *)(size_t)("Batch 1 Upserted");
  ASSERT_EQ(CFC_OK, cfc_room_dao_upsert_batch(note_dao, notes, 1u, 0u));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(note_sync, "n1", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_CREATED, st);

  /* delete_by_id_string on LOCAL_CREATED removes from outbox */
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_string(note_dao, "n1"));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(note_sync, "n1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  /* delete_all removes LOCAL_CREATED "n2" from outbox and marks clean "n0" as
   * LOCAL_DELETED tombstone! */
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_all(note_dao));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(note_sync, "n2", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(note_sync, "n0", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_DELETED, st);

  /* Test DAO destroy detaching note_sync->dao cleanly before note_sync destroy
   */
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&note_dao));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_get_pending_count(note_sync, &pend_cnt));
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&note_sync));

  /* Test DB close detaching sync->dao cleanly before sync destroy */
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_pending_count(sync, &pend_cnt));
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&task_dao));
  PASS();
}

/** @brief Core Phase 6 Room Sync JSON and outbox test suite. */
SUITE(room_sync_suite) {
  RUN_TEST(test_room_json_meta_all_types_and_errors);
  RUN_TEST(test_room_json_codecs_reflection_and_collections);
  RUN_TEST(test_room_sync_lifecycle_and_outbox_coalescing);
}

#endif /* !CFC_NO_SIGNALS */

SUITE_EXTERN(room_sync_protocol_suite);
SUITE_EXTERN(room_sync_faults_suite);
SUITE_EXTERN(room_sync_branches_suite);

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
  RUN_SUITE(room_sync_suite);
  RUN_SUITE(room_sync_protocol_suite);
  RUN_SUITE(room_sync_faults_suite);
  RUN_SUITE(room_sync_branches_suite);
  GREATEST_MAIN_END();
}
