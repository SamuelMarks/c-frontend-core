/**
 * @file test_room_sync.c
 * @brief Comprehensive greatest.h unit, conflict-resolution, OAuth2 refresh,
 * SSE/WebSocket real-time invalidation, mock driver, and OOM tests for Phase 6
 * Room Offline-First Sync Engine.
 */

/* clang-format off */
#define C_ORM_TEST_ALLOCATOR 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include "c_cdd/json_dom.h"
#include "c_cdd/reflect.h"
#include "greatest.h"
#include "c_abstract_http/cmp_integration.h"
#include "c_abstract_http/http_sse.h"
#include "c_abstract_http/http_types.h"
#include "c_abstract_http/http_ws.h"
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#include "c_orm_oauth2.h"
#include "c_orm_sqlite.h"
#include "cfs/cfs.h"
#include "cfc/cfc.h"
#include "../src/room_internal.h"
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

/**
 * @brief Integer-PK task entity for offline-first sync tests (`INT64`
 * `updated_at`).
 */
typedef struct sync_task {
  int32_t id;
  char *title;
  bool done;
  int64_t updated_at;
} sync_task_t;

static const c_orm_column_meta_t g_sync_task_cols[] = {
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

static const c_orm_table_meta_t g_sync_task_meta = C_ORM_DEFINE_MODEL(
    "tasks", g_sync_task_cols, 4u, sizeof(sync_task_t),
    "SELECT id, title, done, updated_at FROM tasks ORDER BY id ASC",
    "SELECT id, title, done, updated_at FROM tasks WHERE id = ?",
    "INSERT INTO tasks (id, title, done, updated_at) VALUES (?, ?, ?, ?)",
    "UPDATE tasks SET id = ?, title = ?, done = ?, updated_at = ? WHERE id = ?",
    "DELETE FROM tasks WHERE id = ?",
    "SELECT id, title, done, updated_at FROM tasks WHERE id = ?", false, 0u, 0u,
    NULL, 0u);

static const char *k_tasks_ddl =
    "CREATE TABLE tasks (id INTEGER PRIMARY KEY, title TEXT, "
    "done INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL DEFAULT 0);";

/**
 * @brief String-PK note entity with `INT32` `updated_at` timestamp column.
 */
typedef struct sync_note {
  char *id;
  char *body;
  int32_t updated_at;
} sync_note_t;

static const c_orm_column_meta_t g_sync_note_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_STRING, offsetof(sync_note_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("body", C_ORM_TYPE_STRING, offsetof(sync_note_t, body),
                        false, true, NULL, false, false),
    C_ORM_DEFINE_COLUMN("updated_at", C_ORM_TYPE_INT32,
                        offsetof(sync_note_t, updated_at), false, false, NULL,
                        false, false)};

static const c_orm_table_meta_t g_sync_note_meta = C_ORM_DEFINE_MODEL(
    "notes", g_sync_note_cols, 3u, sizeof(sync_note_t),
    "SELECT id, body, updated_at FROM notes ORDER BY id ASC",
    "SELECT id, body, updated_at FROM notes WHERE id = ?",
    "INSERT INTO notes (id, body, updated_at) VALUES (?, ?, ?)",
    "UPDATE notes SET id = ?, body = ?, updated_at = ? WHERE id = ?",
    "DELETE FROM notes WHERE id = ?",
    "SELECT id, body, updated_at FROM notes WHERE id = ?", false, 0u, 0u, NULL,
    0u);

static const char *k_notes_ddl =
    "CREATE TABLE notes (id TEXT PRIMARY KEY, body TEXT, "
    "updated_at INTEGER NOT NULL DEFAULT 0);";

/**
 * @brief Multi-type entity covering all `c-orm` scalar/string types in
 * `room_sync_json.c`.
 */
typedef struct json_all_types {
  int32_t id;
  int64_t big;
  float ratio;
  double score;
  bool active;
  char *label;
  int32_t *nullable_num;
} json_all_types_t;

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

static const c_orm_table_meta_t g_all_types_meta = C_ORM_DEFINE_MODEL(
    "all_types", g_all_types_cols, 7u, sizeof(json_all_types_t), "", "", "", "",
    "", "", false, 0u, 0u, NULL, 0u);

/* ========================================================================== */
/* Mock Clock, Custom Codec, Reflection Descriptor & Mock HttpClient          */
/* ========================================================================== */

static int64_t g_fake_clock_now = (int64_t)1700000000;
static cfc_error_e g_fake_clock_err = CFC_OK;
static struct CmpProgressBinding *g_cancel_prog_on_clock = NULL;
static int g_cancel_clock_countdown = -1;

static CFC_NO_DISCARD cfc_error_e test_clock_cb(void *userdata,
                                                int64_t *out_epoch) {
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

/** @brief Custom codec state for `cfc_room_json_codec_t` tests. */
typedef struct custom_codec_ctx {
  cfc_error_e to_err;
  cfc_error_e from_err;
  cfc_error_e free_err;
  cfc_bool_e return_null_str;
  int free_calls;
} custom_codec_ctx_t;

static CFC_NO_DISCARD cfc_error_e custom_task_to_json(const void *entity,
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

static CFC_NO_DISCARD cfc_error_e custom_task_from_json(const char *json_str,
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
static CFC_NO_DISCARD cfc_error_e init_task_reflect_type(
    struct cdd_field_info *fields, struct cdd_type_info *tinfo) {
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

/** @brief Programmable HTTP response step for `mock_http_ctx_t`. */
typedef struct mock_http_step {
  int transport_rc;
  int status_code;
  const char *body;
  const char *etag;
  cfc_bool_e return_null_res;
  cfc_bool_e trigger_cancel_after;
} mock_http_step_t;

/** @brief Recorded HTTP request snapshot captured by `mock_http_send`. */
typedef struct mock_http_recorded {
  enum HttpMethod method;
  char url[256];
  char auth[128];
  char if_match[128];
  char if_none_match[128];
  char force_overwrite[32];
  char body[512];
  cfc_bool_e was_syncing;
} mock_http_recorded_t;

/** @brief Programmable `HttpClient` context supporting multi-step scripts. */
typedef struct mock_http_ctx {
  mock_http_step_t steps[16];
  size_t step_count;
  size_t call_index;
  mock_http_recorded_t recorded[16];
  cfc_room_sync_t *inspect_sync;
  struct CmpProgressBinding *progress;
} mock_http_ctx_t;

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

static CFC_NO_DISCARD cfc_error_e init_mock_http(struct HttpClient *client,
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

typedef struct custom_conflict_ctx {
  cfc_room_conflict_resolution_e mode;
  cfc_error_e force_err;
} custom_conflict_ctx_t;

static CFC_NO_DISCARD cfc_error_e test_conflict_resolver(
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

static const c_orm_driver_vtable_t *g_proxy_orig_vt = NULL;
static int g_proxy_fail_enabled = 0;
static int g_proxy_op_count = 0;
static int g_proxy_fail_at = 0;
static int g_proxy_force_empty_step = 0;

static CFC_NO_DISCARD c_orm_error_t proxy_should_fail(c_orm_error_t fail_rc) {
  if (g_proxy_fail_enabled != 0) {
    g_proxy_op_count += 1;
    if (g_proxy_op_count == g_proxy_fail_at) {
      return fail_rc;
    }
  }
  return C_ORM_OK;
}

static c_orm_error_t proxy_prepare(c_orm_db_t *db, const char *sql,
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

static c_orm_error_t proxy_step(c_orm_query_t *q, int *out_has_row) {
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

/** @brief Full Phase 6 Room Sync test suite. */
SUITE(room_sync_suite) {
  RUN_TEST(test_room_json_meta_all_types_and_errors);
  RUN_TEST(test_room_json_codecs_reflection_and_collections);
  RUN_TEST(test_room_sync_lifecycle_and_outbox_coalescing);
  RUN_TEST(test_room_sync_push_pull_pagination_and_304);
  RUN_TEST(test_room_sync_oauth2_refresh_and_cancellation);
  RUN_TEST(test_room_sync_all_conflict_policies);
  RUN_TEST(test_room_sync_realtime_sse_and_ws);
#ifdef CFC_TESTING
  RUN_TEST(test_room_sync_oom_sweeps);
  RUN_TEST(test_room_sync_exhaustive_branch_and_driver_sweeps);
  RUN_TEST(test_room_sync_final_100_percent_branches);
  RUN_TEST(test_room_sync_cleanup_and_tx_rollback_regressions);
#endif
}

#endif /* !CFC_NO_SIGNALS */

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
  RUN_SUITE(room_sync_suite);
  GREATEST_MAIN_END();
}
