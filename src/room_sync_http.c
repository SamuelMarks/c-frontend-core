/**
 * @file room_sync_http.c
 * @brief Room offline-first sync engine lifecycle, reactive telemetry signal
 * accessors, URL builders, `CmpProgressBinding` cancellation, and OAuth2 Bearer
 * / 401 refresh-token middleware.
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "c_abstract_http/cmp_integration.h"
#include "c_abstract_http/http_types.h"
#include "c_orm_api.h"
#include "c_orm_oauth2.h"
#include "cfc/string_safe.h"
#include "room_sync_internal.h"
/* clang-format on */

/* ========================================================================== */
/* HTTP & OAuth2 Teardown Helpers                                             */
/* ========================================================================== */

/**
 * @brief Zeroizes a non-NULL NUL-terminated secret string in place via a
 * `volatile` compiler-barrier wipe while preserving `prev_err`.
 * @param str Optional mutable secret string pointer (safe when NULL).
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_scrub_str_destroy(char *str, cfc_error_e prev_err) {
  volatile unsigned char *vp;
  size_t len;
  size_t i;

  if (str != NULL) {
    len = strlen(str);
    vp = (volatile unsigned char *)str;
    for (i = 0u; i < len; ++i) {
      vp[i] = (unsigned char)0u;
    }
  }
  return prev_err;
}

/**
 * @brief Releases an `HttpRequest` whose `url`, `body`, and `headers` array are
 * borrowed or allocated through `alloc`, scrubbing any secret `*bearer_ptr`
 * buffer before freeing while preserving `prev_err`.
 * @param alloc Optional custom allocator used for `*hdrs_ptr` and
 * `*bearer_ptr`.
 * @param req Non-NULL `HttpRequest` struct.
 * @param hdrs_ptr Non-NULL address of `struct HttpHeader *` buffer.
 * @param bearer_ptr Non-NULL address of secret string pointer (may hold NULL).
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_borrowed_req_destroy(
    const cfc_allocator_t *alloc, struct HttpRequest *req,
    struct HttpHeader **hdrs_ptr, char **bearer_ptr, cfc_error_e prev_err) {
  void *hdr_raw;
  void *str_raw;
  int hfr;
  cfc_error_e err;

  req->url = NULL;
  req->body = NULL;
  req->body_len = 0u;
  req->headers.headers = NULL;
  req->headers.count = 0u;
  req->headers.capacity = 0u;
  hfr = http_request_free(req);
  err = (cfc_error_e)((int)prev_err + (hfr * 0));
  hdr_raw = (void *)(*hdrs_ptr);
  *hdrs_ptr = NULL;
  err = cfc_room_free_acc_destroy(alloc, &hdr_raw, err);
  err = cfc_room_scrub_str_destroy(*bearer_ptr, err);
  str_raw = (void *)(*bearer_ptr);
  *bearer_ptr = NULL;
  return cfc_room_free_acc_destroy(alloc, &str_raw, err);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_http_res_destroy(struct HttpResponse **res_ptr, cfc_error_e prev_err) {
  struct HttpResponse *res;
  c_abstract_http_error_t hrc;

  res = *res_ptr;
  *res_ptr = NULL;
  if (res == NULL) {
    return prev_err;
  }
  hrc = http_response_free(res);
  free(res);
  return (cfc_error_e)((int)prev_err + ((int)hrc * 0));
}

/**
 * @brief Frees a `c-orm` heap string (`c_orm_system_free`) and clears `*s_ptr`
 * while preserving `prev_err`.
 * @param s_ptr Non-NULL address of `c-orm` heap string pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_orm_str_destroy(char **s_ptr, cfc_error_e prev_err) {
  char *s;

  s = *s_ptr;
  *s_ptr = NULL;
  if (s == NULL) {
    return prev_err;
  }
  return cfc_room_orm_acc_destroy(c_orm_system_free(s), prev_err);
}

/**
 * @brief Releases all strings inside a `c_orm_oauth2_token_t` struct while
 * preserving `prev_err`.
 * @param tok Non-NULL token struct whose string members were allocated by
 * `c-orm`.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_oauth2_fields_destroy(
    c_orm_oauth2_token_t *tok, cfc_error_e prev_err) {
  cfc_error_e err;

  err = prev_err;
  err = cfc_room_scrub_str_destroy(tok->access_token, err);
  err = cfc_room_orm_str_destroy(&tok->access_token, err);
  err = cfc_room_scrub_str_destroy(tok->refresh_token, err);
  err = cfc_room_orm_str_destroy(&tok->refresh_token, err);
  err = cfc_room_orm_str_destroy(&tok->token_type, err);
  err = cfc_room_orm_str_destroy(&tok->user_id, err);
  err = cfc_room_orm_str_destroy(&tok->scopes, err);
  return err;
}

/**
 * @brief Maps an infallible or optional integer status to `CFC_OK`.
 * @param hrc Integer status returned by `c-abstract-http`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_map_int_ok_destroy(int hrc) {
  return (cfc_error_e)((int)CFC_OK + (hrc * 0));
}

CFC_NO_DISCARD cfc_error_e cfc_room_peek_etag_destroy(
    const struct HttpHeaders *hdrs, const char **out_etag) {
  *out_etag = NULL;
  return cfc_room_map_int_ok_destroy(http_headers_get(hdrs, "ETag", out_etag));
}

CFC_NO_DISCARD cfc_error_e cfc_room_tmp_sync_destroy(cfc_room_sync_t **sync_ptr,
                                                     cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_sync_destroy(sync_ptr), prev_err);
}

/* ========================================================================== */
/* Lifecycle: cfc_room_sync_create & cfc_room_sync_destroy                    */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_create(cfc_room_dao_t *dao, const cfc_room_sync_config_t *config,
                     cfc_room_sync_t **out_sync) {
  static const char *k_outbox_ddl =
      "CREATE TABLE IF NOT EXISTS _cfc_room_sync_outbox ("
      "table_name TEXT NOT NULL, pk_text TEXT NOT NULL, "
      "sync_state INTEGER NOT NULL, local_updated_at INTEGER NOT NULL, "
      "base_etag TEXT, retry_count INTEGER NOT NULL DEFAULT 0, "
      "last_error TEXT, PRIMARY KEY(table_name, pk_text));";
  static const char *k_cursor_ddl =
      "CREATE TABLE IF NOT EXISTS _cfc_room_sync_cursor ("
      "table_name TEXT PRIMARY KEY, last_sync_cursor TEXT, "
      "last_etag TEXT, last_synced_at INTEGER NOT NULL DEFAULT 0);";
  const c_orm_column_meta_t *pk_col;
  void *raw;
  cfc_room_sync_t *inst;
  const char *ts_col;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_options_t sig_opts;
  cfc_signal_payload_u init_val;
  size_t init_pending;
#endif

  if (out_sync == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_sync = NULL;
  if (dao == NULL || dao->db == NULL || config == NULL) {
    return CFC_ERR_INVAL;
  }
  if (config->http_client != NULL &&
      (config->collection_url == NULL || config->collection_url[0] == '\0')) {
    return CFC_ERR_INVAL;
  }
  if (config->conflict_policy == CFC_CONFLICT_CUSTOM &&
      config->conflict_resolver_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_room_sync_find_pk_col(dao->meta, &pk_col);
  if (rc != CFC_OK) {
    return rc;
  }
  if (dao->sync != NULL) {
    return CFC_ERR_CONFLICT;
  }

  rc = cfc_room_db_execute(dao->db, k_outbox_ddl);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_db_execute(dao->db, k_cursor_ddl);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_alloc_calloc(dao->alloc, 1u, sizeof(cfc_room_sync_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  inst = (cfc_room_sync_t *)raw;
  inst->dao = dao;
  if (dao->alloc != NULL) {
    inst->custom_alloc = dao->custom_alloc;
    inst->alloc = &inst->custom_alloc;
  }
  inst->http_client = config->http_client;
  inst->oauth2_token = config->oauth2_token;
  inst->progress_binding = config->progress_binding;
  inst->conflict_policy = config->conflict_policy;
  inst->conflict_resolver_fn = config->conflict_resolver_fn;
  inst->conflict_userdata = config->conflict_userdata;
  inst->json_codec = config->json_codec;
  inst->use_patch_for_updates = config->use_patch_for_updates;
  inst->max_pull_pages =
      (config->max_pull_pages > 0u) ? config->max_pull_pages : 64u;
  inst->clock_fn = config->clock_fn;
  inst->clock_userdata = config->clock_userdata;

  rc = cfc_room_sync_opt_strdup(inst->alloc, config->collection_url,
                                &inst->collection_url);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_refresh_url,
                                &inst->oauth2_refresh_url);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_client_id,
                                &inst->oauth2_client_id);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_client_secret,
                                &inst->oauth2_client_secret);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_token_store_path,
                                &inst->oauth2_token_store_path);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  ts_col = (config->updated_at_column != NULL &&
            config->updated_at_column[0] != '\0')
               ? config->updated_at_column
               : "updated_at";
  rc = cfc_strdup(inst->alloc, ts_col, &inst->updated_at_column);
  if (rc != CFC_OK) {
    goto cleanup;
  }

#ifndef CFC_NO_SIGNALS
  init_pending = 0u;
  rc = cfc_room_sync_get_pending_count(inst, &init_pending);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sig_opts, 0, sizeof(sig_opts));
  sig_opts.alloc = inst->alloc;
  sig_opts.sync_mode = dao->db->sync_mode;

  memset(&init_val, 0, sizeof(init_val));
  init_val.bool_val = CFC_FALSE;
  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_val,
                                  CFC_SIGNAL_TYPE_BOOL, &sig_opts,
                                  &inst->is_syncing_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&init_val, 0, sizeof(init_val));
  init_val.i32_val = (int32_t)init_pending;
  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_val,
                                  CFC_SIGNAL_TYPE_INT32, &sig_opts,
                                  &inst->pending_dirty_count_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&init_val, 0, sizeof(init_val));
  init_val.i32_val = (int32_t)CFC_OK;
  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_val,
                                  CFC_SIGNAL_TYPE_INT32, &sig_opts,
                                  &inst->last_sync_error_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  dao->sync = inst;
  *out_sync = inst;
  return CFC_OK;

cleanup:
  inst->dao = NULL;
  return cfc_room_tmp_sync_destroy(&inst, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_destroy(cfc_room_sync_t **sync) {
  cfc_room_sync_t *inst;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *alloc;
  cfc_error_e err;
  void *raw;
#ifndef CFC_NO_SIGNALS
  cfc_error_e sig_rc;
#endif

  if (sync == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *sync;
  if (inst == NULL) {
    return CFC_OK;
  }
  *sync = NULL;

  if (inst->alloc != NULL) {
    alloc_copy = inst->custom_alloc;
    alloc = &alloc_copy;
  } else {
    alloc = NULL;
  }

  if (inst->dao != NULL) {
    inst->dao->sync = NULL;
    inst->dao = NULL;
  }

  err = CFC_OK;
#ifndef CFC_NO_SIGNALS
  sig_rc = cfc_signal_destroy(&inst->is_syncing_signal);
  err = cfc_room_err_acc_destroy(sig_rc, err);
  sig_rc = cfc_signal_destroy(&inst->pending_dirty_count_signal);
  err = cfc_room_err_acc_destroy(sig_rc, err);
  sig_rc = cfc_signal_destroy(&inst->last_sync_error_signal);
  err = cfc_room_err_acc_destroy(sig_rc, err);
#endif

  raw = (void *)inst->collection_url;
  inst->collection_url = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->oauth2_refresh_url;
  inst->oauth2_refresh_url = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->oauth2_client_id;
  inst->oauth2_client_id = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  err = cfc_room_scrub_str_destroy(inst->oauth2_client_secret, err);
  raw = (void *)inst->oauth2_client_secret;
  inst->oauth2_client_secret = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->oauth2_token_store_path;
  inst->oauth2_token_store_path = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->updated_at_column;
  inst->updated_at_column = NULL;
  err = cfc_room_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_get_is_syncing_signal(
    const cfc_room_sync_t *sync, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (sync == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = sync->is_syncing_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_get_pending_dirty_count_signal(
    const cfc_room_sync_t *sync, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (sync == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = sync->pending_dirty_count_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_get_last_sync_error_signal(
    const cfc_room_sync_t *sync, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (sync == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = sync->last_sync_error_signal;
  return CFC_OK;
#endif
}

/* ========================================================================== */
/* OAuth2 Refresh, HTTP Request Execution & URL Builders                      */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_check_cancel(const cfc_room_sync_t *sync) {
  if (sync->progress_binding != NULL &&
      sync->progress_binding->cancel_requested != 0) {
    return CFC_ERR_CANCELLED;
  }
  return CFC_OK;
}

/**
 * @brief Sequence-point-safe helper reading `*mapped_ptr` after `call_rc` has
 * populated it.
 * @param call_rc Return status from `cfc_error_from_http`.
 * @param mapped_ptr Non-NULL pointer to mapped `cfc_error_e`.
 * @return `*mapped_ptr`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_return_mapped_destroy(
    cfc_error_e call_rc, const cfc_error_e *mapped_ptr) {
  return (cfc_error_e)((int)(*mapped_ptr) + ((int)call_rc * 0));
}

/**
 * @brief Translates a `c-abstract-http` error code and HTTP status code into
 * `cfc_error_e`.
 * @param http_err Return code from `c-abstract-http`.
 * @param status_code HTTP status code (0 if transport failed).
 * @return Mapped `cfc_error_e`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_http_err_map(c_abstract_http_error_t http_err, int status_code) {
  cfc_error_e mapped;

  mapped = CFC_ERR_NETWORK;
  return cfc_room_return_mapped_destroy(
      cfc_error_from_http((int)http_err, status_code, &mapped), &mapped);
}

CFC_NO_DISCARD cfc_error_e cfc_room_http_status_err_destroy(int status_code) {
  return cfc_room_http_err_map(C_ABSTRACT_HTTP_SUCCESS, status_code);
}

/**
 * @brief Binds `prog` onto non-NULL `req` via `cmp_http_bind_request`.
 * @param req Non-NULL HTTP request struct.
 * @param prog Non-NULL progress & cancellation binding.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_bind_prog_destroy(
    struct HttpRequest *req, struct CmpProgressBinding *prog) {
  return cfc_room_map_int_ok_destroy(cmp_http_bind_request(req, prog));
}

/**
 * @brief Evaluates `c_orm_oauth2_is_token_valid` on non-NULL `tok` and
 * `out_valid`.
 * @param tok Non-NULL OAuth2 token struct.
 * @param now Current UNIX timestamp in seconds.
 * @param out_valid Non-NULL output receiving boolean validity.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_check_tok_valid_destroy(
    const c_orm_oauth2_token_t *tok, int64_t now, int *out_valid) {
  return (
      cfc_error_e)((int)CFC_OK +
                   ((int)c_orm_oauth2_is_token_valid(tok, now, out_valid) * 0));
}

/**
 * @brief Adds `prefix_len` plus the RFC 3986 percent-encoded length of `str`
 * into `*io_total`.
 * @param str Non-NULL NUL-terminated string.
 * @param prefix_len Constant byte length of the query key prefix.
 * @param io_total Non-NULL in/out total byte length accumulator.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_add_urlencode_len_destroy(
    const char *str, size_t prefix_len, size_t *io_total) {
  size_t len;
  size_t i;
  unsigned char ch;

  len = prefix_len;
  for (i = 0u; str[i] != '\0'; ++i) {
    ch = (unsigned char)str[i];
    if ((ch >= (unsigned char)'A' && ch <= (unsigned char)'Z') ||
        (ch >= (unsigned char)'a' && ch <= (unsigned char)'z') ||
        (ch >= (unsigned char)'0' && ch <= (unsigned char)'9') ||
        ch == (unsigned char)'-' || ch == (unsigned char)'_' ||
        ch == (unsigned char)'.' || ch == (unsigned char)'~') {
      len += 1u;
    } else {
      len += 3u;
    }
  }
  *io_total += len;
  return CFC_OK;
}

/**
 * @brief Appends `&key=percent_encoded(val)` to `dst` at `*pos`.
 * @param dst Destination buffer.
 * @param pos Non-NULL in/out write offset.
 * @param prefix Non-NULL literal prefix (e.g. `"&client_id="`).
 * @param val Non-NULL value string to percent-encode.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_urlencode_append_destroy(
    char *dst, size_t *pos, const char *prefix, const char *val) {
  static const char *k_hex = "0123456789ABCDEF";
  size_t p_len;
  size_t i;
  size_t p;
  unsigned char ch;

  p = *pos;
  p_len = strlen(prefix);
  memcpy(dst + p, prefix, p_len);
  p += p_len;
  for (i = 0u; val[i] != '\0'; ++i) {
    ch = (unsigned char)val[i];
    if ((ch >= (unsigned char)'A' && ch <= (unsigned char)'Z') ||
        (ch >= (unsigned char)'a' && ch <= (unsigned char)'z') ||
        (ch >= (unsigned char)'0' && ch <= (unsigned char)'9') ||
        ch == (unsigned char)'-' || ch == (unsigned char)'_' ||
        ch == (unsigned char)'.' || ch == (unsigned char)'~') {
      dst[p++] = (char)ch;
    } else {
      dst[p++] = '%';
      dst[p++] = k_hex[(ch >> 4) & 0x0Fu];
      dst[p++] = k_hex[ch & 0x0Fu];
    }
  }
  dst[p] = '\0';
  *pos = p;
  return CFC_OK;
}

/**
 * @brief Builds an `application/x-www-form-urlencoded` OAuth2 refresh-token
 * request body allocated through `sync->alloc`.
 * @param sync Non-NULL sync engine handle with non-empty `refresh_token`.
 * @param out_body Non-NULL output receiving heap form body string.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_build_refresh_body(const cfc_room_sync_t *sync, char **out_body) {
  size_t total;
  size_t pos;
  void *raw;
  char *buf;
  cfc_error_e rc;

  *out_body = NULL;
  total = 0u;
  rc = cfc_room_add_urlencode_len_destroy(sync->oauth2_token->refresh_token,
                                          39u, &total);
  if (sync->oauth2_client_id != NULL) {
    rc =
        cfc_room_add_urlencode_len_destroy(sync->oauth2_client_id, 11u, &total);
  }
  if (sync->oauth2_client_secret != NULL) {
    rc = cfc_room_add_urlencode_len_destroy(sync->oauth2_client_secret, 15u,
                                            &total);
  }
  if (sync->oauth2_token->scopes != NULL &&
      sync->oauth2_token->scopes[0] != '\0') {
    rc = cfc_room_add_urlencode_len_destroy(sync->oauth2_token->scopes, 7u,
                                            &total);
  }

  rc = cfc_alloc_malloc(sync->alloc, total + 1u, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  buf = (char *)raw;
  pos = 0u;
  rc = cfc_room_urlencode_append_destroy(
      buf, &pos, "grant_type=refresh_token&refresh_token=",
      sync->oauth2_token->refresh_token);
  if (sync->oauth2_client_id != NULL) {
    rc = cfc_room_urlencode_append_destroy(
        buf, &pos, "&client_id=", sync->oauth2_client_id);
  }
  if (sync->oauth2_client_secret != NULL) {
    rc = cfc_room_urlencode_append_destroy(
        buf, &pos, "&client_secret=", sync->oauth2_client_secret);
  }
  if (sync->oauth2_token->scopes != NULL &&
      sync->oauth2_token->scopes[0] != '\0') {
    rc = cfc_room_urlencode_append_destroy(
        buf, &pos, "&scope=", sync->oauth2_token->scopes);
  }
  *out_body = buf;
  return rc;
}

/**
 * @brief Translates a `c-abstract-http` transport error into `cfc_error_e`,
 * honoring `sync->progress_binding->cancel_requested` when `cmp_integration`
 * aborts an in-flight transfer with `C_ABSTRACT_HTTP_ERR_IO`.
 * @param sync Non-NULL sync engine handle.
 * @param http_err Non-zero error code from `http_client_send`.
 * @return `CFC_ERR_CANCELLED` if cancellation was requested, else mapped error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_transport_err_map(
    const cfc_room_sync_t *sync, c_abstract_http_error_t http_err) {
  if (sync->progress_binding != NULL &&
      sync->progress_binding->cancel_requested != 0) {
    return CFC_ERR_CANCELLED;
  }
  return cfc_room_http_err_map(http_err, 0);
}

/**
 * @brief Sends an HTTP request via `sync->http_client` and maps any transport
 * or cancellation error into `cfc_error_e`.
 * @param sync Non-NULL sync engine handle.
 * @param req Non-NULL HTTP request.
 * @param out_res Non-NULL output receiving allocated `HttpResponse *`.
 * @return `CFC_OK` on success, or mapped transport/cancellation error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_send_http(const cfc_room_sync_t *sync, struct HttpRequest *req,
                        struct HttpResponse **out_res) {
  c_abstract_http_error_t hrc;

  hrc = http_client_send(sync->http_client, req, out_res);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_room_sync_transport_err_map(sync, hrc);
  }
  return CFC_OK;
}

/**
 * @brief Parses an OAuth2 JSON token response body into `out_tok`.
 * @param body_str Non-NULL NUL-terminated JSON string.
 * @param out_tok Non-NULL output token structure.
 * @return `CFC_OK` on success, or `CFC_ERR_AUTH`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_parse_oauth2_json(
    const char *body_str, c_orm_oauth2_token_t *out_tok) {
  c_orm_error_t orm_rc;

  orm_rc = c_orm_oauth2_token_parse_json(body_str, out_tok);
  if (orm_rc != C_ORM_OK) {
    return (cfc_error_e)((int)CFC_ERR_AUTH + ((int)orm_rc * 0));
  }
  return CFC_OK;
}

/**
 * @brief Executes an OAuth2 `grant_type=refresh_token` exchange against
 * `sync->oauth2_refresh_url`, rotating `sync->oauth2_token` and optionally
 * persisting it via `c_orm_store_token_secure_at`.
 * @param sync Non-NULL sync engine handle.
 * @return `CFC_OK` on successful token rotation, `CFC_ERR_CANCELLED`, or
 * `CFC_ERR_AUTH`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_refresh_oauth2(cfc_room_sync_t *sync) {
  struct HttpRequest req;
  struct HttpHeader *hdrs;
  void *hdrs_raw;
  char *form_body;
  struct HttpResponse *res;
  c_orm_oauth2_token_t parsed;
  char *body_str;
  void *body_raw;
  int64_t now;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->oauth2_refresh_url == NULL ||
      sync->oauth2_token->refresh_token == NULL ||
      sync->oauth2_token->refresh_token[0] == '\0') {
    return CFC_ERR_AUTH;
  }

  memset(&req, 0, sizeof(req));
  hdrs = NULL;
  hdrs_raw = NULL;
  form_body = NULL;
  res = NULL;
  body_raw = NULL;
  memset(&parsed, 0, sizeof(parsed));
  cleanup_rc = CFC_OK;

  rc = cfc_room_sync_build_refresh_body(sync, &form_body);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_alloc_calloc(sync->alloc, 4u, sizeof(struct HttpHeader), &hdrs_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hdrs = (struct HttpHeader *)hdrs_raw;

  req.method = HTTP_POST;
  req.url = sync->oauth2_refresh_url;
  req.body = (void *)form_body;
  req.body_len = strlen(form_body);
  hdrs[0].key = (char *)(size_t)("Content-Type");
  hdrs[0].value = (char *)(size_t)("application/x-www-form-urlencoded");
  hdrs[1].key = (char *)(size_t)("Accept");
  hdrs[1].value = (char *)(size_t)("application/json");
  req.headers.headers = hdrs;
  req.headers.count = 2u;
  req.headers.capacity = 4u;

  if (sync->progress_binding != NULL) {
    cleanup_rc = cfc_room_err_acc_destroy(
        cfc_room_bind_prog_destroy(&req, sync->progress_binding), cleanup_rc);
  }

  rc = cfc_room_sync_send_http(sync, &req, &res);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cleanup_rc = cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs,
                                             &form_body, cleanup_rc);
  if (res == NULL || res->status_code < 200 || res->status_code >= 300 ||
      res->body == NULL || res->body_len == 0u) {
    rc = CFC_ERR_AUTH;
    goto cleanup;
  }

  rc = cfc_alloc_malloc(sync->alloc, res->body_len + 1u, &body_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  body_str = (char *)body_raw;
  memcpy(body_str, res->body, res->body_len);
  body_str[res->body_len] = '\0';
  cleanup_rc = cfc_room_http_res_destroy(&res, cleanup_rc);

  rc = cfc_room_parse_oauth2_json(body_str, &parsed);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cleanup_rc = cfc_room_scrub_str_destroy((char *)body_raw, cleanup_rc);
  cleanup_rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, cleanup_rc);
  if (parsed.access_token == NULL || parsed.access_token[0] == '\0') {
    rc = CFC_ERR_AUTH;
    goto cleanup;
  }

  now = (int64_t)0;
  rc = cfc_room_sync_now(sync, &now);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  parsed.created_at = now;

  if (parsed.refresh_token == NULL) {
    parsed.refresh_token = sync->oauth2_token->refresh_token;
    sync->oauth2_token->refresh_token = NULL;
  }
  cleanup_rc = cfc_room_oauth2_fields_destroy(sync->oauth2_token, cleanup_rc);
  *sync->oauth2_token = parsed;
  memset(&parsed, 0, sizeof(parsed));

  if (sync->oauth2_token_store_path != NULL) {
    rc = cfc_room_orm_acc_destroy(
        c_orm_store_token_secure_at(sync->oauth2_token,
                                    sync->oauth2_token_store_path),
        CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = CFC_OK;

cleanup:
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_oauth2_fields_destroy(&parsed, rc);
  rc = cfc_room_scrub_str_destroy((char *)body_raw, rc);
  rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, rc);
  rc = cfc_room_http_res_destroy(&res, rc);
  return cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs, &form_body,
                                       rc);
}

/**
 * @brief Sends a single HTTP request with configured headers, Bearer auth, and
 * `CmpProgressBinding` using `sync->alloc` for header buffers.
 * @param sync Non-NULL sync engine handle.
 * @param method HTTP verb (`HTTP_GET`, `HTTP_POST`, `HTTP_PUT`, `HTTP_PATCH`,
 * `HTTP_DELETE`).
 * @param url Non-NULL destination URL.
 * @param json_body Optional JSON request body (may be NULL).
 * @param if_match Optional `If-Match` ETag header value (may be NULL).
 * @param if_none_match Optional `If-None-Match` ETag header value (may be
 * NULL).
 * @param force_overwrite Attach `X-Force-Overwrite: true` when `CFC_TRUE`.
 * @param out_res Non-NULL output receiving `struct HttpResponse *`.
 * @return `CFC_OK` when a response was received (caller inspects
 * `(*out_res)->status_code`), or mapped transport/OOM/cancellation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_send_once(
    cfc_room_sync_t *sync, enum HttpMethod method, const char *url,
    const char *json_body, const char *if_match, const char *if_none_match,
    cfc_bool_e force_overwrite, struct HttpResponse **out_res) {
  struct HttpRequest req;
  struct HttpHeader *hdrs;
  void *hdrs_raw;
  char *bearer_val;
  void *bearer_raw;
  size_t tok_len;
  size_t n_hdrs;
  cfc_error_e rc;

  *out_res = NULL;
  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    return rc;
  }

  hdrs_raw = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 8u, sizeof(struct HttpHeader), &hdrs_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  hdrs = (struct HttpHeader *)hdrs_raw;
  bearer_val = NULL;
  n_hdrs = 0u;

  memset(&req, 0, sizeof(req));
  req.method = method;
  req.url = (char *)(size_t)url;

  if (sync->progress_binding != NULL) {
    rc = cfc_room_bind_prog_destroy(&req, sync->progress_binding);
  }

  if (sync->oauth2_token != NULL) {
    tok_len = strlen(sync->oauth2_token->access_token);
    rc = cfc_alloc_malloc(sync->alloc, 7u + tok_len + 1u, &bearer_raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    bearer_val = (char *)bearer_raw;
    memcpy(bearer_val, "Bearer ", 7u);
    memcpy(bearer_val + 7u, sync->oauth2_token->access_token, tok_len + 1u);
    hdrs[n_hdrs].key = (char *)(size_t)("Authorization");
    hdrs[n_hdrs].value = bearer_val;
    n_hdrs += 1u;
  }

  hdrs[n_hdrs].key = (char *)(size_t)("Accept");
  hdrs[n_hdrs].value = (char *)(size_t)("application/json");
  n_hdrs += 1u;

  if (json_body != NULL) {
    hdrs[n_hdrs].key = (char *)(size_t)("Content-Type");
    hdrs[n_hdrs].value = (char *)(size_t)("application/json");
    n_hdrs += 1u;
    req.body = (void *)(size_t)json_body;
    req.body_len = strlen(json_body);
  }

  if (if_match != NULL) {
    hdrs[n_hdrs].key = (char *)(size_t)("If-Match");
    hdrs[n_hdrs].value = (char *)(size_t)if_match;
    n_hdrs += 1u;
  }

  if (if_none_match != NULL && if_none_match[0] != '\0') {
    hdrs[n_hdrs].key = (char *)(size_t)("If-None-Match");
    hdrs[n_hdrs].value = (char *)(size_t)if_none_match;
    n_hdrs += 1u;
  }

  if (force_overwrite == CFC_TRUE) {
    hdrs[n_hdrs].key = (char *)(size_t)("X-Force-Overwrite");
    hdrs[n_hdrs].value = (char *)(size_t)("true");
    n_hdrs += 1u;
  }

  req.headers.headers = hdrs;
  req.headers.count = n_hdrs;
  req.headers.capacity = 8u;

  rc = cfc_room_sync_send_http(sync, &req, out_res);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (*out_res == NULL) {
    rc = CFC_ERR_NETWORK;
    goto cleanup;
  }

cleanup:
  if (rc != CFC_OK) {
    rc = cfc_room_http_res_destroy(out_res, rc);
  }
  return cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs, &bearer_val,
                                       rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_send_authed(
    cfc_room_sync_t *sync, enum HttpMethod method, const char *url,
    const char *json_body, const char *if_match, const char *if_none_match,
    cfc_bool_e force_overwrite, struct HttpResponse **out_res) {
  int64_t now;
  int is_valid;
  cfc_bool_e did_preflight_refresh;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  *out_res = NULL;
  did_preflight_refresh = CFC_FALSE;
  cleanup_rc = CFC_OK;

  if (sync->oauth2_token != NULL) {
    is_valid = 1;
    if (sync->oauth2_token->access_token == NULL ||
        sync->oauth2_token->access_token[0] == '\0') {
      is_valid = 0;
    } else if (sync->oauth2_token->expires_in > 0) {
      now = (int64_t)0;
      rc = cfc_room_sync_now(sync, &now);
      if (rc != CFC_OK) {
        return rc;
      }
      rc = cfc_room_check_tok_valid_destroy(sync->oauth2_token, now, &is_valid);
    }
    if (is_valid == 0) {
      rc = cfc_room_sync_refresh_oauth2(sync);
      if (rc != CFC_OK) {
        return rc;
      }
      did_preflight_refresh = CFC_TRUE;
    }
  }

  rc = cfc_room_sync_send_once(sync, method, url, json_body, if_match,
                               if_none_match, force_overwrite, out_res);
  if (rc != CFC_OK) {
    return rc;
  }

  if ((*out_res)->status_code == 401 && sync->oauth2_token != NULL &&
      did_preflight_refresh == CFC_FALSE) {
    cleanup_rc = cfc_room_http_res_destroy(out_res, cleanup_rc);
    rc = cfc_room_sync_refresh_oauth2(sync);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_sync_send_once(sync, method, url, json_body, if_match,
                                 if_none_match, force_overwrite, out_res);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  if ((*out_res)->status_code == 401 || (*out_res)->status_code == 403) {
    rc = cfc_room_http_res_destroy(out_res, CFC_ERR_AUTH);
  }

cleanup:
  return cfc_room_err_acc_destroy(rc, cleanup_rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_item_url(
    const cfc_room_sync_t *sync, const char *pk_text, char **out_url) {
  size_t base_len;
  size_t pk_len;
  void *raw;
  char *buf;
  cfc_error_e rc;

  base_len = strlen(sync->collection_url);
  while (base_len > 0u && sync->collection_url[base_len - 1u] == '/') {
    base_len -= 1u;
  }
  pk_len = strlen(pk_text);
  rc = cfc_alloc_malloc(sync->alloc, base_len + 1u + pk_len + 1u, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  buf = (char *)raw;
  memcpy(buf, sync->collection_url, base_len);
  buf[base_len] = '/';
  memcpy(buf + base_len + 1u, pk_text, pk_len + 1u);
  *out_url = buf;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_pull_url(
    const cfc_room_sync_t *sync, const char *cursor, char **out_url) {
  size_t base_len;
  size_t cur_len;
  char sep;
  void *raw;
  char *buf;
  cfc_error_e rc;

  if (cursor[0] == '\0') {
    return cfc_strdup(sync->alloc, sync->collection_url, out_url);
  }
  base_len = strlen(sync->collection_url);
  cur_len = strlen(cursor);
  sep = (strchr(sync->collection_url, '?') != NULL) ? '&' : '?';
  rc = cfc_alloc_malloc(sync->alloc, base_len + 7u + cur_len + 1u, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  buf = (char *)raw;
  memcpy(buf, sync->collection_url, base_len);
  buf[base_len] = sep;
  memcpy(buf + base_len + 1u, "since=", 6u);
  memcpy(buf + base_len + 7u, cursor, cur_len + 1u);
  *out_url = buf;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_extract_obj_body(
    const cfc_room_sync_t *sync, const struct HttpResponse *res,
    char **out_json) {
  size_t off;
  void *raw;
  char *buf;
  cfc_error_e rc;

  *out_json = NULL;
  if (res->body == NULL || res->body_len == 0u) {
    return CFC_OK;
  }
  buf = (char *)res->body;
  off = 0u;
  while (off < res->body_len && (buf[off] == ' ' || buf[off] == '\t' ||
                                 buf[off] == '\r' || buf[off] == '\n')) {
    off += 1u;
  }
  if (off >= res->body_len || buf[off] != '{') {
    return CFC_OK;
  }
  rc = cfc_alloc_malloc(sync->alloc, res->body_len + 1u, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  memcpy(raw, res->body, res->body_len);
  ((char *)raw)[res->body_len] = '\0';
  *out_json = (char *)raw;
  return CFC_OK;
}
