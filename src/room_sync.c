/**
 * @file room_sync.c
 * @brief Room offline-first synchronization engine (NetworkBoundResource):
 * outbox & cursor metadata tables, mutation coalescing, OAuth2 Bearer & 401
 * auto-refresh, 4-policy conflict resolution, and push/pull delta execution.
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "c_cdd/json_dom.h"
#include "c_abstract_http/cmp_integration.h"
#include "c_abstract_http/http_types.h"
#include "c_orm_api.h"
#include "c_orm_oauth2.h"
#include "cfc/string_safe.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Internal snapshot of a pending dirty outbox row queued for HTTP push.
 */
typedef struct cfc_room_outbox_work_item {
  /** @brief Owned heap copy of primary key text. */
  char *pk_text;
  /** @brief Outbox synchronization state (`CREATED`, `UPDATED`, `DELETED`). */
  cfc_room_sync_state_e sync_state;
  /** @brief Local mutation timestamp in UNIX epoch seconds. */
  int64_t local_updated_at;
  /** @brief Optional owned heap copy of `base_etag` (NULL when unset). */
  char *base_etag;
} cfc_room_outbox_work_item_t;

/* ========================================================================== */
/* Teardown & Error Accumulation Helpers (*_destroy)                          */
/* ========================================================================== */

/**
 * @brief Finalizes a prepared `c_orm_query_t` statement while preserving
 * `prev_err`.
 * @param orm_db Non-NULL underlying `c_orm_db_t` connection.
 * @param query Non-NULL prepared statement handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_stmt_fin_destroy(
    c_orm_db_t *orm_db, c_orm_query_t *query, cfc_error_e prev_err) {
  return cfc_room_orm_acc_destroy(orm_db->vtable->finalize(query), prev_err);
}

/**
 * @brief Releases an `HttpRequest` whose `url`, `body`, and `headers` array are
 * borrowed or allocated through `alloc`, while preserving `prev_err`.
 * @param alloc Optional custom allocator used for `*hdrs_ptr` and
 * `*bearer_ptr`.
 * @param req Non-NULL `HttpRequest` struct.
 * @param hdrs_ptr Non-NULL address of `struct HttpHeader *` buffer.
 * @param bearer_ptr Optional address of `"Bearer ..."` string pointer.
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
  str_raw = (void *)(*bearer_ptr);
  *bearer_ptr = NULL;
  return cfc_room_free_acc_destroy(alloc, &str_raw, err);
}

/**
 * @brief Frees a `c-abstract-http` `HttpResponse *` box and its internal
 * headers/body while preserving `prev_err`.
 * @param res_ptr Non-NULL address of `struct HttpResponse *` (`*res_ptr` may be
 * NULL).
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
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
  err = cfc_room_orm_str_destroy(&tok->access_token, err);
  err = cfc_room_orm_str_destroy(&tok->refresh_token, err);
  err = cfc_room_orm_str_destroy(&tok->token_type, err);
  err = cfc_room_orm_str_destroy(&tok->user_id, err);
  err = cfc_room_orm_str_destroy(&tok->scopes, err);
  return err;
}

/**
 * @brief Frees hydrated entity columns/relations and frees the entity buffer
 * `*entity_ptr` via `alloc`, preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param alloc Optional custom allocator used to allocate `*entity_ptr`.
 * @param entity_ptr Non-NULL address of entity buffer pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_entity_box_destroy(
    const c_orm_table_meta_t *meta, const cfc_allocator_t *alloc,
    void **entity_ptr, cfc_error_e prev_err) {
  void *box;

  box = *entity_ptr;
  *entity_ptr = NULL;
  if (box != NULL) {
    return cfc_room_free_acc_destroy(
        alloc, &box,
        cfc_room_err_acc_destroy(cfc_room_entity_free_fields(meta, box),
                                 prev_err));
  }
  return prev_err;
}

/**
 * @brief Frees hydrated entity columns/relations in-place on `entity` while
 * preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param entity Non-NULL entity struct buffer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_clear_entity_fields_destroy(
    const c_orm_table_meta_t *meta, void *entity, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_entity_free_fields(meta, entity),
                                  prev_err);
}

/**
 * @brief Frees an optional heap C string `*str_ptr` via `alloc` while
 * preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param str_ptr Non-NULL address of string pointer (`*str_ptr` may be NULL).
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_cstr_destroy(
    const cfc_allocator_t *alloc, char **str_ptr, cfc_error_e prev_err) {
  void *raw;

  raw = (void *)(*str_ptr);
  *str_ptr = NULL;
  return cfc_room_free_acc_destroy(alloc, &raw, prev_err);
}

/**
 * @brief Maps an infallible or optional integer status to `CFC_OK`.
 * @param hrc Integer status returned by `c-abstract-http`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_map_int_ok_destroy(int hrc) {
  return (cfc_error_e)((int)CFC_OK + (hrc * 0));
}

/**
 * @brief Looks up an optional `"ETag"` header value in `hdrs` (`*out_etag`
 * becomes NULL when absent).
 * @param hdrs Non-NULL HTTP headers collection.
 * @param out_etag Non-NULL output receiving borrowed header value or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_peek_etag_destroy(
    const struct HttpHeaders *hdrs, const char **out_etag) {
  *out_etag = NULL;
  return cfc_room_map_int_ok_destroy(http_headers_get(hdrs, "ETag", out_etag));
}

/**
 * @brief Binds an optional string column (`bind_string` when non-empty,
 * `bind_null` when NULL or empty) on `query`.
 * @param orm_db Non-NULL `c-orm` database connection.
 * @param query Non-NULL prepared statement.
 * @param index 1-based parameter index.
 * @param val Optional string value.
 * @return `CFC_OK` on success, or mapped driver bind error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_bind_opt_str(c_orm_db_t *orm_db,
                                                        c_orm_query_t *query,
                                                        int index,
                                                        const char *val) {
  cfc_error_e tmp;

  if (val != NULL && val[0] != '\0') {
    return cfc_room_orm_err_ex(orm_db->vtable->bind_string(query, index, val),
                               &tmp);
  }
  return cfc_room_orm_err_ex(orm_db->vtable->bind_null(query, index), &tmp);
}

/**
 * @brief Frees a `cfc_room_array_t` while preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param arr Non-NULL array pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_arr_destroy(const c_orm_table_meta_t *meta, cfc_room_array_t *arr,
                          cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_array_free(meta, arr), prev_err);
}

/**
 * @brief Frees a dynamic array of `cfc_room_outbox_work_item_t` items while
 * preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param items_ptr Non-NULL address of work items array pointer.
 * @param count Number of initialized entries in `*items_ptr`.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_work_items_destroy(
    const cfc_allocator_t *alloc, cfc_room_outbox_work_item_t **items_ptr,
    size_t count, cfc_error_e prev_err) {
  cfc_room_outbox_work_item_t *items;
  size_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  items = *items_ptr;
  *items_ptr = NULL;
  if (items == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    raw = (void *)items[i].pk_text;
    items[i].pk_text = NULL;
    err = cfc_room_free_acc_destroy(alloc, &raw, err);
    raw = (void *)items[i].base_etag;
    items[i].base_etag = NULL;
    err = cfc_room_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)items;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

/**
 * @brief Destroys a temporary `cfc_room_sync_t` handle while preserving
 * `prev_err`.
 * @param sync_ptr Non-NULL address of sync engine pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_tmp_sync_destroy(cfc_room_sync_t **sync_ptr, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_sync_destroy(sync_ptr), prev_err);
}

/* ========================================================================== */
/* Primary Key & Timestamp Introspection Helpers                              */
/* ========================================================================== */

/**
 * @brief Formats a signed 64-bit integer into base-10 ASCII in `dst`.
 * @param val Signed 64-bit integer value.
 * @param dst Non-NULL destination buffer (`cap >= 1`).
 * @param cap Destination buffer capacity in bytes.
 * @return `CFC_OK` on success, or `CFC_ERR_OVERFLOW` if `cap` is too small.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_format_i64(int64_t val, char *dst,
                                                      size_t cap) {
  char rev[24];
  uint64_t uval;
  size_t need;
  size_t pos;
  size_t rlen;

  if (val < (int64_t)0) {
    uval = (uint64_t)(-(val + (int64_t)1)) + (uint64_t)1u;
  } else {
    uval = (uint64_t)val;
  }
  rlen = 0u;
  do {
    rev[rlen++] = (char)('0' + (int)(uval % (uint64_t)10u));
    uval /= (uint64_t)10u;
  } while (uval > (uint64_t)0u);

  need = rlen + ((val < (int64_t)0) ? 2u : 1u);
  if (cap < need) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }

  pos = 0u;
  if (val < (int64_t)0) {
    dst[pos++] = '-';
  }
  while (rlen > 0u) {
    rlen -= 1u;
    dst[pos++] = rev[rlen];
  }
  dst[pos] = '\0';
  return CFC_OK;
}

/**
 * @brief Locates the primary key column descriptor inside `meta`.
 * @param meta Entity table metadata.
 * @param out_col Non-NULL output receiving `const c_orm_column_meta_t *`.
 * @return `CFC_OK` if found, or `CFC_ERR_INVAL`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_find_pk_col(
    const c_orm_table_meta_t *meta, const c_orm_column_meta_t **out_col) {
  size_t i;

  *out_col = NULL;
  if (meta == NULL || meta->columns == NULL || meta->num_columns == 0u) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < meta->num_columns; ++i) {
    if (meta->columns[i].is_pk) {
      *out_col = &meta->columns[i];
      return CFC_OK;
    }
  }
  return CFC_ERR_INVAL;
}

/**
 * @brief Resolves the pre-validated primary key column on an attached sync DAO
 * (`cfc_room_sync_create` guarantees at least one PK column exists).
 * @param meta Non-NULL validated table metadata.
 * @param out_col Non-NULL output receiving PK column pointer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_pk_col_destroy(
    const c_orm_table_meta_t *meta, const c_orm_column_meta_t **out_col) {
  return cfc_room_sync_find_pk_col(meta, out_col);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_extract_pk_text(
    const c_orm_table_meta_t *meta, const void *entity, char *out_buf,
    size_t buf_cap) {
  const c_orm_column_meta_t *pk_col;
  const void *field_ptr;
  int32_t i32_val;
  int64_t i64_val;
  const char *str_val;
  cfc_error_e rc;

  if (out_buf == NULL || buf_cap == 0u || entity == NULL) {
    return CFC_ERR_INVAL;
  }
  out_buf[0] = '\0';
  rc = cfc_room_sync_find_pk_col(meta, &pk_col);
  if (rc != CFC_OK) {
    return rc;
  }

  field_ptr = (const void *)((const char *)entity + pk_col->offset);
  if (pk_col->type == C_ORM_TYPE_INT32) {
    memcpy(&i32_val, field_ptr, sizeof(i32_val));
    return cfc_room_format_i64((int64_t)i32_val, out_buf, buf_cap);
  }
  if (pk_col->type == C_ORM_TYPE_INT64) {
    memcpy(&i64_val, field_ptr, sizeof(i64_val));
    return cfc_room_format_i64(i64_val, out_buf, buf_cap);
  }
  if (pk_col->type == C_ORM_TYPE_STRING) {
    memcpy(&str_val, field_ptr, sizeof(str_val));
    if (str_val == NULL || str_val[0] == '\0') {
      return CFC_ERR_INVAL;
    }
    return cfc_strcpy_s(out_buf, buf_cap, str_val);
  }
  if (pk_col->type == C_ORM_TYPE_CHAR_FIXED) {
    str_val = (const char *)field_ptr;
    if (str_val[0] == '\0') {
      return CFC_ERR_INVAL;
    }
    return cfc_strcpy_s(out_buf, buf_cap, str_val);
  }
  return CFC_ERR_UNSUPPORTED;
}

/**
 * @brief Parses an `int32_t` decimal primary key from `pk_text`.
 * @param pk_text Non-NULL, non-empty NUL-terminated decimal string.
 * @param out_id Non-NULL output receiving parsed `int32_t`.
 * @return `CFC_OK` on valid decimal integer, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_parse_i32(const char *pk_text,
                                                          int32_t *out_id) {
  char *endp;
  long v;

  endp = NULL;
  v = strtol(pk_text, &endp, 10);
  if (endp == pk_text || *endp != '\0') {
    return CFC_ERR_PARSE;
  }
  *out_id = (int32_t)v;
  return CFC_OK;
}

/**
 * @brief Loads a local entity row from `dao` matching `pk_text`.
 * @param dao Non-NULL attached DAO handle.
 * @param pk_text Non-NULL primary key text string.
 * @param out_entity Non-NULL zeroed entity struct buffer.
 * @return `CFC_OK` if found, `CFC_ERR_NOT_FOUND` if absent, or error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_load_local_by_pk(
    cfc_room_dao_t *dao, const char *pk_text, void *out_entity) {
  const c_orm_column_meta_t *pk_col;
  int32_t i32_id;
  cfc_error_e rc;

  rc = cfc_room_sync_pk_col_destroy(dao->meta, &pk_col);
  if (pk_col->type == C_ORM_TYPE_INT32) {
    i32_id = 0;
    rc = cfc_room_sync_parse_i32(pk_text, &i32_id);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_room_dao_find_by_id_int32(dao, i32_id, out_entity);
  }
  if (pk_col->type == C_ORM_TYPE_STRING) {
    return cfc_room_dao_find_by_id_string(dao, pk_text, out_entity);
  }
  return cfc_room_dao_find_one_by_string(dao, pk_col->name, pk_text,
                                         out_entity);
}

/**
 * @brief Deletes a local entity row from `dao->db->orm_db` by `pk_text` without
 * recording an outbox mutation.
 * @param dao Non-NULL attached DAO handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_local_raw(cfc_room_dao_t *dao, const char *pk_text) {
  const c_orm_column_meta_t *pk_col;
  int32_t i32_id;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;

  rc = cfc_room_sync_pk_col_destroy(dao->meta, &pk_col);
  if (pk_col->type == C_ORM_TYPE_INT32) {
    i32_id = 0;
    rc = cfc_room_sync_parse_i32(pk_text, &i32_id);
    if (rc != CFC_OK) {
      return rc;
    }
    orm_rc = c_orm_delete_by_id_int32(dao->db->orm_db, dao->meta, i32_id);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_orm_err_ex(orm_rc, &tmp);
    }
    return CFC_OK;
  }
  orm_rc = c_orm_delete_by_id_string(dao->db->orm_db, dao->meta, pk_text);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

/**
 * @brief Reads current UNIX timestamp from `c_orm_oauth2_get_current_timestamp`
 * into a non-NULL `out_now`.
 * @param out_now Non-NULL output receiving UNIX epoch seconds.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_now_default_destroy(int64_t *out_now) {
  return (cfc_error_e)((int)CFC_OK +
                       ((int)c_orm_oauth2_get_current_timestamp(out_now) * 0));
}

/**
 * @brief Retrieves the current UNIX timestamp in seconds from `sync->clock_fn`
 * or `c_orm_oauth2_get_current_timestamp`.
 * @param sync Non-NULL sync engine handle.
 * @param out_now Non-NULL output receiving UNIX epoch seconds.
 * @return `CFC_OK` on success, or percolated clock error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_now(const cfc_room_sync_t *sync,
                                                    int64_t *out_now) {
  *out_now = (int64_t)0;
  if (sync->clock_fn != NULL) {
    return sync->clock_fn(sync->clock_userdata, out_now);
  }
  return cfc_room_now_default_destroy(out_now);
}

/**
 * @brief Extracts an integer `updated_at` timestamp from `entity` when
 * `sync->updated_at_column` exists on `meta`, falling back to `fallback_ts`.
 * @param sync Non-NULL sync engine handle with attached `dao`.
 * @param entity Optional entity struct pointer (may be NULL).
 * @param fallback_ts Fallback timestamp when column is absent or NULL.
 * @return Extracted timestamp in seconds/ms, or `fallback_ts`.
 */
static int64_t cfc_room_calc_entity_updated_at(const cfc_room_sync_t *sync,
                                               const void *entity,
                                               int64_t fallback_ts) {
  const c_orm_table_meta_t *meta;
  size_t i;
  const void *fptr;
  int32_t v32;
  int64_t v64;

  if (entity == NULL) {
    return fallback_ts;
  }
  meta = sync->dao->meta;
  for (i = 0u; i < meta->num_columns; ++i) {
    if (strcmp(meta->columns[i].name, sync->updated_at_column) == 0) {
      fptr = (const void *)((const char *)entity + meta->columns[i].offset);
      if (meta->columns[i].type == C_ORM_TYPE_INT64) {
        memcpy(&v64, fptr, sizeof(v64));
        return v64;
      }
      if (meta->columns[i].type == C_ORM_TYPE_INT32) {
        memcpy(&v32, fptr, sizeof(v32));
        return (int64_t)v32;
      }
    }
  }
  return fallback_ts;
}

/* ========================================================================== */
/* Reactive Telemetry Signal Helpers                                          */
/* ========================================================================== */

/**
 * @brief Updates `sync->is_syncing_signal` when signals are enabled.
 * @param sync Non-NULL sync engine handle.
 * @param is_syncing Boolean syncing flag.
 * @return `CFC_OK` on success, or signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_emit_syncing(cfc_room_sync_t *sync, cfc_bool_e is_syncing) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = ((int)(sync != NULL) * 0) + ((int)is_syncing * 0);
  return (cfc_error_e)((int)CFC_OK + zero_mask);
#else
  return cfc_signal_bool_set(sync->is_syncing_signal, is_syncing);
#endif
}

/**
 * @brief Updates `sync->is_syncing_signal` to `CFC_FALSE` on teardown/exit
 * while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_clear_syncing_destroy(
    cfc_room_sync_t *sync, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_sync_emit_syncing(sync, CFC_FALSE),
                                  prev_err);
}

/**
 * @brief Updates `sync->last_sync_error_signal` when signals are enabled,
 * preserving `sync_err` as return value when `sync_err != CFC_OK`.
 * @param sync Non-NULL sync engine handle.
 * @param sync_err Error status to record and return.
 * @return `sync_err` if non-OK, otherwise signal update result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_record_err_destroy(cfc_room_sync_t *sync, cfc_error_e sync_err) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = (int)(sync != NULL) * 0;
  return (cfc_error_e)((int)sync_err + zero_mask);
#else
  return cfc_room_err_acc_destroy(
      cfc_signal_int32_set(sync->last_sync_error_signal, (int32_t)sync_err),
      sync_err);
#endif
}

/**
 * @brief Re-queries pending dirty outbox count and updates
 * `sync->pending_dirty_count_signal`.
 * @param sync Non-NULL sync engine handle.
 * @return `CFC_OK` on success, or percolated DB/signal error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_refresh_pending_signal(cfc_room_sync_t *sync) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = (int)(sync != NULL) * 0;
  return (cfc_error_e)((int)CFC_OK + zero_mask);
#else
  size_t cnt;
  cfc_error_e rc;

  cnt = 0u;
  rc = cfc_room_sync_get_pending_count(sync, &cnt);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_int32_set(sync->pending_dirty_count_signal, (int32_t)cnt);
#endif
}

/**
 * @brief Refreshes `pending_dirty_count_signal` while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_refresh_pending_destroy(
    cfc_room_sync_t *sync, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_sync_refresh_pending_signal(sync),
                                  prev_err);
}

/* ========================================================================== */
/* SQLite Outbox & Cursor Table Operations                                    */
/* ========================================================================== */

/**
 * @brief Copies up to `cap - 1` characters of `src` into `dst` and
 * NUL-terminates.
 * @param dst Non-NULL destination buffer (`cap >= 1`).
 * @param cap Capacity of `dst` in bytes.
 * @param src Non-NULL NUL-terminated source string.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_copy_trunc_destroy(char *dst,
                                                              size_t cap,
                                                              const char *src) {
  size_t n;

  n = strlen(src);
  if (n >= cap) {
    n = cap - 1u;
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
  return CFC_OK;
}

/**
 * @brief Validates that `sync` and its attached `dao` and `db` are active.
 * @param sync Sync engine handle to validate.
 * @return `CFC_OK` when valid, or `CFC_ERR_INVAL`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_check(const cfc_room_sync_t *sync) {
  if (sync == NULL || sync->dao == NULL || sync->dao->db == NULL) {
    return CFC_ERR_INVAL;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_get_outbox_entry(cfc_room_sync_t *sync, const char *pk_text,
                               cfc_room_sync_outbox_entry_t *out_entry) {
  static const char *k_sql =
      "SELECT sync_state, local_updated_at, base_etag, retry_count, last_error "
      "FROM _cfc_room_sync_outbox WHERE table_name = ? AND pk_text = ?";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;
  int has_row;
  int is_null_flag;
  int32_t st_i32;
  const char *s_col;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (pk_text == NULL || pk_text[0] == '\0' || out_entry == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_entry, 0, sizeof(*out_entry));

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  orm_rc = orm_db->vtable->bind_string(q, 2, pk_text);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }

  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  if (has_row == 0) {
    return cfc_room_stmt_fin_destroy(orm_db, q, CFC_ERR_NOT_FOUND);
  }

  st_i32 = 0;
  orm_rc = orm_db->vtable->get_int32(q, 0, &st_i32);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  out_entry->sync_state = (cfc_room_sync_state_e)st_i32;

  orm_rc = orm_db->vtable->get_int64(q, 1, &out_entry->local_updated_at);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }

  is_null_flag = 1;
  orm_rc = orm_db->vtable->is_null(q, 2, &is_null_flag);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  if (is_null_flag == 0) {
    s_col = NULL;
    orm_rc = orm_db->vtable->get_string(q, 2, &s_col);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
    rc = cfc_room_copy_trunc_destroy(out_entry->base_etag,
                                     sizeof(out_entry->base_etag), s_col);
  }

  orm_rc = orm_db->vtable->get_int32(q, 3, &out_entry->retry_count);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }

  is_null_flag = 1;
  orm_rc = orm_db->vtable->is_null(q, 4, &is_null_flag);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  if (is_null_flag == 0) {
    s_col = NULL;
    orm_rc = orm_db->vtable->get_string(q, 4, &s_col);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
    rc = cfc_room_copy_trunc_destroy(out_entry->last_error,
                                     sizeof(out_entry->last_error), s_col);
  }

  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_get_row_state(cfc_room_sync_t *sync, const char *pk_text,
                            cfc_room_sync_state_e *out_state) {
  cfc_room_sync_outbox_entry_t entry;
  cfc_error_e rc;

  if (out_state == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_state = CFC_SYNC_CLEAN;
  rc = cfc_room_sync_get_outbox_entry(sync, pk_text, &entry);
  if (rc != CFC_OK) {
    if (rc == CFC_ERR_NOT_FOUND) {
      return (cfc_error_e)((int)rc - (int)CFC_ERR_NOT_FOUND);
    }
    return rc;
  }
  *out_state = entry.sync_state;
  return CFC_OK;
}

/**
 * @brief Writes or replaces a row in `_cfc_room_sync_outbox`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param state Target synchronization state.
 * @param updated_at Mutation timestamp in epoch seconds.
 * @param base_etag Optional base ETag string (NULL or `""` binds SQL NULL).
 * @param retry_count Push retry counter.
 * @param last_error Optional error message (NULL or `""` binds SQL NULL).
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_write_outbox_row(
    cfc_room_sync_t *sync, const char *pk_text, cfc_room_sync_state_e state,
    int64_t updated_at, const char *base_etag, int32_t retry_count,
    const char *last_error) {
  static const char *k_sql =
      "INSERT OR REPLACE INTO _cfc_room_sync_outbox "
      "(table_name, pk_text, sync_state, local_updated_at, base_etag, "
      "retry_count, last_error) VALUES (?, ?, ?, ?, ?, ?, ?)";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;
  int has_row;

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  orm_rc = orm_db->vtable->bind_string(q, 2, pk_text);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  orm_rc = orm_db->vtable->bind_int32(q, 3, (int32_t)state);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  orm_rc = orm_db->vtable->bind_int64(q, 4, updated_at);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 5, base_etag);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
    return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
  }
  orm_rc = orm_db->vtable->bind_int32(q, 6, retry_count);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 7, last_error);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
    return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
  }

  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

/**
 * @brief Deletes a row from `_cfc_room_sync_outbox` for `(table_name,
 * pk_text)`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_outbox_row(cfc_room_sync_t *sync, const char *pk_text) {
  static const char *k_sql = "DELETE FROM _cfc_room_sync_outbox WHERE "
                             "table_name = ? AND pk_text = ?";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  int has_row;

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  orm_rc = orm_db->vtable->bind_string(q, 2, pk_text);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

/**
 * @brief Marks `pk_text` clean in the outbox: retains a `CFC_SYNC_CLEAN` row if
 * `etag` is non-empty (so future updates send `If-Match`), or removes the
 * outbox row completely when `etag` is empty/NULL.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param etag Optional server ETag string.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_mark_row_clean(
    cfc_room_sync_t *sync, const char *pk_text, const char *etag) {
  int64_t now;
  cfc_error_e rc;

  if (etag != NULL && etag[0] != '\0') {
    now = (int64_t)0;
    rc = cfc_room_sync_now(sync, &now);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_room_sync_write_outbox_row(sync, pk_text, CFC_SYNC_CLEAN, now,
                                          etag, 0, NULL);
  }
  return cfc_room_sync_delete_outbox_row(sync, pk_text);
}

/**
 * @brief Coalesces a local mutation (`CREATE`, `UPDATE`, `DELETE`) into
 * `_cfc_room_sync_outbox` and refreshes `pending_dirty_count_signal`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @param op Local mutation kind.
 * @return `CFC_OK` on success, or percolated DB/signal error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_coalesce_outbox(
    cfc_room_sync_t *sync, const char *pk_text, cfc_room_sync_mut_op_e op) {
  cfc_room_sync_outbox_entry_t cur;
  cfc_bool_e has_existing;
  cfc_room_sync_state_e next_state;
  int64_t now;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (pk_text == NULL || pk_text[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  memset(&cur, 0, sizeof(cur));
  has_existing = CFC_TRUE;
  rc = cfc_room_sync_get_outbox_entry(sync, pk_text, &cur);
  if (rc != CFC_OK) {
    if (rc != CFC_ERR_NOT_FOUND) {
      return rc;
    }
    has_existing = CFC_FALSE;
    cur.sync_state = CFC_SYNC_CLEAN;
  }

  if (op == CFC_ROOM_MUT_DELETE) {
    if (has_existing == CFC_TRUE && cur.sync_state == CFC_SYNC_LOCAL_CREATED) {
      rc = cfc_room_sync_delete_outbox_row(sync, pk_text);
      if (rc != CFC_OK) {
        return rc;
      }
      return cfc_room_sync_refresh_pending_signal(sync);
    }
    now = (int64_t)0;
    rc = cfc_room_sync_now(sync, &now);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_write_outbox_row(sync, pk_text, CFC_SYNC_LOCAL_DELETED,
                                        now, cur.base_etag, 0, NULL);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_room_sync_refresh_pending_signal(sync);
  }

  now = (int64_t)0;
  rc = cfc_room_sync_now(sync, &now);
  if (rc != CFC_OK) {
    return rc;
  }

  if (op == CFC_ROOM_MUT_CREATE) {
    if (has_existing == CFC_TRUE && cur.sync_state == CFC_SYNC_LOCAL_DELETED) {
      next_state = CFC_SYNC_LOCAL_UPDATED;
    } else {
      next_state = CFC_SYNC_LOCAL_CREATED;
    }
  } else {
    if (has_existing == CFC_TRUE && cur.sync_state == CFC_SYNC_LOCAL_CREATED) {
      next_state = CFC_SYNC_LOCAL_CREATED;
    } else {
      next_state = CFC_SYNC_LOCAL_UPDATED;
    }
  }

  rc = cfc_room_sync_write_outbox_row(sync, pk_text, next_state, now,
                                      cur.base_etag, 0, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_room_sync_refresh_pending_signal(sync);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_record_created(cfc_room_sync_t *sync,
                                                        const char *pk_text) {
  return cfc_room_sync_coalesce_outbox(sync, pk_text, CFC_ROOM_MUT_CREATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_record_updated(cfc_room_sync_t *sync,
                                                        const char *pk_text) {
  return cfc_room_sync_coalesce_outbox(sync, pk_text, CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_record_deleted(cfc_room_sync_t *sync,
                                                        const char *pk_text) {
  return cfc_room_sync_coalesce_outbox(sync, pk_text, CFC_ROOM_MUT_DELETE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_set_base_etag(cfc_room_sync_t *sync,
                                                       const char *pk_text,
                                                       const char *base_etag) {
  cfc_room_sync_outbox_entry_t cur;
  int64_t ts;
  cfc_error_e now_rc;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (pk_text == NULL || pk_text[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  memset(&cur, 0, sizeof(cur));
  rc = cfc_room_sync_get_outbox_entry(sync, pk_text, &cur);
  if (rc != CFC_OK) {
    if (rc != CFC_ERR_NOT_FOUND) {
      return rc;
    }
    if (base_etag == NULL || base_etag[0] == '\0') {
      return (cfc_error_e)((int)rc - (int)CFC_ERR_NOT_FOUND);
    }
    ts = (int64_t)0;
    now_rc = cfc_room_sync_now(sync, &ts);
    if (now_rc != CFC_OK) {
      return now_rc;
    }
    return (cfc_error_e)((int)cfc_room_sync_write_outbox_row(
                             sync, pk_text, CFC_SYNC_CLEAN, ts, base_etag, 0,
                             NULL) +
                         (((int)rc - (int)CFC_ERR_NOT_FOUND) * 0));
  }

  if (cur.sync_state == CFC_SYNC_CLEAN &&
      (base_etag == NULL || base_etag[0] == '\0')) {
    return cfc_room_sync_delete_outbox_row(sync, pk_text);
  }
  return cfc_room_sync_write_outbox_row(sync, pk_text, cur.sync_state,
                                        cur.local_updated_at, base_etag,
                                        cur.retry_count, cur.last_error);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_get_pending_count(cfc_room_sync_t *sync, size_t *out_count) {
  static const char *k_sql = "SELECT COUNT(*) FROM _cfc_room_sync_outbox "
                             "WHERE table_name = ? AND sync_state != 0";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;
  int has_row;
  int64_t cnt_val;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = 0u;

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  if (has_row != 0) {
    cnt_val = (int64_t)0;
    orm_rc = orm_db->vtable->get_int64(q, 0, &cnt_val);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
    if (cnt_val > (int64_t)0) {
      *out_count = (size_t)cnt_val;
    }
  }
  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_get_cursor(
    cfc_room_sync_t *sync, char *out_cursor_buf, size_t cursor_buf_cap,
    char *out_etag_buf, size_t etag_buf_cap, int64_t *out_last_synced_at) {
  static const char *k_sql =
      "SELECT last_sync_cursor, last_etag, last_synced_at "
      "FROM _cfc_room_sync_cursor WHERE table_name = ?";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;
  int has_row;
  int is_null_flag;
  const char *s_col;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if ((out_cursor_buf != NULL && cursor_buf_cap == 0u) ||
      (out_etag_buf != NULL && etag_buf_cap == 0u)) {
    return CFC_ERR_INVAL;
  }
  if (out_cursor_buf != NULL) {
    out_cursor_buf[0] = '\0';
  }
  if (out_etag_buf != NULL) {
    out_etag_buf[0] = '\0';
  }
  if (out_last_synced_at != NULL) {
    *out_last_synced_at = (int64_t)0;
  }

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  if (has_row == 0) {
    return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
  }

  if (out_cursor_buf != NULL) {
    is_null_flag = 1;
    orm_rc = orm_db->vtable->is_null(q, 0, &is_null_flag);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
    if (is_null_flag == 0) {
      s_col = NULL;
      orm_rc = orm_db->vtable->get_string(q, 0, &s_col);
      if (orm_rc != C_ORM_OK) {
        return cfc_room_stmt_fin_destroy(orm_db, q,
                                         cfc_room_orm_err_ex(orm_rc, &tmp));
      }
      rc = cfc_strcpy_s(out_cursor_buf, cursor_buf_cap, s_col);
      if (rc != CFC_OK) {
        cfc_error_e clean_rc;
        clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
        return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
      }
    }
  }

  if (out_etag_buf != NULL) {
    is_null_flag = 1;
    orm_rc = orm_db->vtable->is_null(q, 1, &is_null_flag);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
    if (is_null_flag == 0) {
      s_col = NULL;
      orm_rc = orm_db->vtable->get_string(q, 1, &s_col);
      if (orm_rc != C_ORM_OK) {
        return cfc_room_stmt_fin_destroy(orm_db, q,
                                         cfc_room_orm_err_ex(orm_rc, &tmp));
      }
      rc = cfc_strcpy_s(out_etag_buf, etag_buf_cap, s_col);
      if (rc != CFC_OK) {
        cfc_error_e clean_rc;
        clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
        return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
      }
    }
  }

  if (out_last_synced_at != NULL) {
    orm_rc = orm_db->vtable->get_int64(q, 2, out_last_synced_at);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(orm_db, q,
                                       cfc_room_orm_err_ex(orm_rc, &tmp));
    }
  }
  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

/**
 * @brief Upserts `(last_sync_cursor, last_etag, last_synced_at)` in
 * `_cfc_room_sync_cursor`.
 * @param sync Non-NULL sync engine handle.
 * @param cursor Optional cursor string (NULL or `""` binds SQL NULL).
 * @param etag Optional ETag string (NULL or `""` binds SQL NULL).
 * @param synced_at Epoch timestamp in seconds.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_save_cursor(cfc_room_sync_t *sync, const char *cursor,
                          const char *etag, int64_t synced_at) {
  static const char *k_sql =
      "INSERT OR REPLACE INTO _cfc_room_sync_cursor "
      "(table_name, last_sync_cursor, last_etag, last_synced_at) "
      "VALUES (?, ?, ?, ?)";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;
  int has_row;

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 2, cursor);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
    return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 3, etag);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
    return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
  }
  orm_rc = orm_db->vtable->bind_int64(q, 4, synced_at);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }
  return cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
}

/* ========================================================================== */
/* DAO Mutation Hooks                                                         */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_entities(cfc_room_dao_t *dao, const void *entities_array,
                              size_t count, cfc_room_sync_mut_op_e op) {
  size_t i;
  const void *elem;
  char pk_buf[256];
  cfc_error_e rc;

  if (dao->sync == NULL || dao->sync->suppress_outbox == CFC_TRUE) {
    return CFC_OK;
  }
  for (i = 0u; i < count; ++i) {
    elem = (const void *)((const char *)entities_array +
                          (i * dao->meta->struct_size));
    rc = cfc_room_sync_extract_pk_text(dao->meta, elem, pk_buf, sizeof(pk_buf));
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_coalesce_outbox(dao->sync, pk_buf, op);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_pk_deleted(cfc_room_dao_t *dao, const char *pk_text) {
  if (dao->sync == NULL || dao->sync->suppress_outbox == CFC_TRUE ||
      pk_text[0] == '\0') {
    return CFC_OK;
  }
  return cfc_room_sync_coalesce_outbox(dao->sync, pk_text, CFC_ROOM_MUT_DELETE);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_delete_all_pre(cfc_room_dao_t *dao) {
  cfc_room_array_t all_rows;
  cfc_error_e rc;

  if (dao->sync == NULL || dao->sync->suppress_outbox == CFC_TRUE) {
    return CFC_OK;
  }
  memset(&all_rows, 0, sizeof(all_rows));
  rc = cfc_room_dao_find_all(dao, &all_rows);
  if (rc != CFC_OK) {
    return rc;
  }
  if (all_rows.length > 0u) {
    return cfc_room_sync_arr_destroy(
        dao->meta, &all_rows,
        cfc_room_sync_on_dao_entities(dao, all_rows.data, all_rows.length,
                                      CFC_ROOM_MUT_DELETE));
  }
  return cfc_room_sync_arr_destroy(dao->meta, &all_rows, CFC_OK);
}

/* ========================================================================== */
/* Lifecycle: cfc_room_sync_create & cfc_room_sync_destroy                    */
/* ========================================================================== */

/**
 * @brief Duplicates `src` via `alloc` when `src` is non-NULL and non-empty.
 * @param alloc Optional custom allocator.
 * @param src Optional source string.
 * @param out_dup Non-NULL output pointer receiving duplicated string or NULL.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_opt_strdup(
    const cfc_allocator_t *alloc, const char *src, char **out_dup) {
  *out_dup = NULL;
  if (src == NULL || src[0] == '\0') {
    return CFC_OK;
  }
  return cfc_strdup(alloc, src, out_dup);
}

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
    dao->sync = NULL;
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_refresh_url,
                                &inst->oauth2_refresh_url);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_client_id,
                                &inst->oauth2_client_id);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_client_secret,
                                &inst->oauth2_client_secret);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }
  rc = cfc_room_sync_opt_strdup(inst->alloc, config->oauth2_token_store_path,
                                &inst->oauth2_token_store_path);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }

  ts_col = (config->updated_at_column != NULL &&
            config->updated_at_column[0] != '\0')
               ? config->updated_at_column
               : "updated_at";
  rc = cfc_strdup(inst->alloc, ts_col, &inst->updated_at_column);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }

#ifndef CFC_NO_SIGNALS
  init_pending = 0u;
  rc = cfc_room_sync_get_pending_count(inst, &init_pending);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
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
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }

  memset(&init_val, 0, sizeof(init_val));
  init_val.i32_val = (int32_t)init_pending;
  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_val,
                                  CFC_SIGNAL_TYPE_INT32, &sig_opts,
                                  &inst->pending_dirty_count_signal);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }

  memset(&init_val, 0, sizeof(init_val));
  init_val.i32_val = (int32_t)CFC_OK;
  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_val,
                                  CFC_SIGNAL_TYPE_INT32, &sig_opts,
                                  &inst->last_sync_error_signal);
  if (rc != CFC_OK) {
    inst->dao = NULL;
    return cfc_room_tmp_sync_destroy(&inst, rc);
  }
#endif

  dao->sync = inst;
  *out_sync = inst;
  return CFC_OK;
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

/**
 * @brief Checks whether cooperative cancellation has been requested via
 * `sync->progress_binding`.
 * @param sync Non-NULL sync engine handle.
 * @return `CFC_ERR_CANCELLED` if `cancel_requested != 0`, else `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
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
 * @brief Upserts `entity` on `sync->dao` with `suppress_outbox` temporarily
 * enabled.
 * @param sync Non-NULL sync engine handle.
 * @param entity Non-NULL entity struct to upsert.
 * @return `CFC_OK` on success, or percolated DAO error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_upsert_suppressed(cfc_room_sync_t *sync, const void *entity) {
  cfc_error_e rc;

  sync->suppress_outbox = CFC_TRUE;
  rc = cfc_room_dao_upsert(sync->dao, entity);
  if (rc != CFC_OK) {
    sync->suppress_outbox = CFC_FALSE;
    return rc;
  }
  sync->suppress_outbox = CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief Deletes `pk_text` locally on `sync->dao` with `suppress_outbox`
 * temporarily enabled.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_suppressed(cfc_room_sync_t *sync, const char *pk_text) {
  cfc_error_e rc;

  sync->suppress_outbox = CFC_TRUE;
  rc = cfc_room_sync_delete_local_raw(sync->dao, pk_text);
  if (rc != CFC_OK) {
    sync->suppress_outbox = CFC_FALSE;
    return rc;
  }
  sync->suppress_outbox = CFC_FALSE;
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
  c_abstract_http_error_t hrc;
  c_orm_error_t orm_rc;
  char *body_str;
  void *body_raw;
  int64_t now;
  cfc_error_e tmp;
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

  form_body = NULL;
  rc = cfc_room_sync_build_refresh_body(sync, &form_body);
  if (rc != CFC_OK) {
    return rc;
  }

  hdrs_raw = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 4u, sizeof(struct HttpHeader), &hdrs_raw);
  if (rc != CFC_OK) {
    return cfc_room_cstr_destroy(sync->alloc, &form_body, rc);
  }
  hdrs = (struct HttpHeader *)hdrs_raw;

  memset(&req, 0, sizeof(req));
  req.method = HTTP_POST;
  req.url = sync->oauth2_refresh_url;
  req.body = (void *)form_body;
  req.body_len = strlen(form_body);
  hdrs[0].key = (char *)(size_t) "Content-Type";
  hdrs[0].value = (char *)(size_t) "application/x-www-form-urlencoded";
  hdrs[1].key = (char *)(size_t) "Accept";
  hdrs[1].value = (char *)(size_t) "application/json";
  req.headers.headers = hdrs;
  req.headers.count = 2u;
  req.headers.capacity = 4u;

  if (sync->progress_binding != NULL) {
    rc = cfc_room_bind_prog_destroy(&req, sync->progress_binding);
  }

  res = NULL;
  hrc = http_client_send(sync->http_client, &req, &res);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_room_http_res_destroy(
        &res, cfc_room_borrowed_req_destroy(
                  sync->alloc, &req, &hdrs, &form_body,
                  cfc_room_sync_transport_err_map(sync, hrc)));
  }
  rc = cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs, &form_body,
                                     CFC_OK);
  if (res == NULL || res->status_code < 200 || res->status_code >= 300 ||
      res->body == NULL || res->body_len == 0u) {
    return cfc_room_http_res_destroy(&res, CFC_ERR_AUTH);
  }

  rc = cfc_alloc_malloc(sync->alloc, res->body_len + 1u, &body_raw);
  if (rc != CFC_OK) {
    return cfc_room_http_res_destroy(&res, rc);
  }
  body_str = (char *)body_raw;
  memcpy(body_str, res->body, res->body_len);
  body_str[res->body_len] = '\0';
  rc = cfc_room_http_res_destroy(&res, CFC_OK);

  memset(&parsed, 0, sizeof(parsed));
  orm_rc = c_orm_oauth2_token_parse_json(body_str, &parsed);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_oauth2_fields_destroy(
        &parsed, cfc_room_free_acc_destroy(
                     sync->alloc, &body_raw,
                     (cfc_error_e)((int)CFC_ERR_AUTH + ((int)orm_rc * 0))));
  }
  rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, rc);
  if (parsed.access_token == NULL || parsed.access_token[0] == '\0') {
    return cfc_room_oauth2_fields_destroy(&parsed, CFC_ERR_AUTH);
  }

  now = (int64_t)0;
  rc = cfc_room_sync_now(sync, &now);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_oauth2_fields_destroy(&parsed, rc);
    return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
  }
  parsed.created_at = now;

  if (parsed.refresh_token == NULL) {
    parsed.refresh_token = sync->oauth2_token->refresh_token;
    sync->oauth2_token->refresh_token = NULL;
  }
  rc = cfc_room_oauth2_fields_destroy(sync->oauth2_token, CFC_OK);
  *sync->oauth2_token = parsed;

  if (sync->oauth2_token_store_path != NULL) {
    orm_rc = c_orm_store_token_secure_at(sync->oauth2_token,
                                         sync->oauth2_token_store_path);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_orm_err_ex(orm_rc, &tmp);
    }
  }
  return rc;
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
  c_abstract_http_error_t hrc;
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
      return cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs,
                                           &bearer_val, rc);
    }
    bearer_val = (char *)bearer_raw;
    memcpy(bearer_val, "Bearer ", 7u);
    memcpy(bearer_val + 7u, sync->oauth2_token->access_token, tok_len + 1u);
    hdrs[n_hdrs].key = (char *)(size_t) "Authorization";
    hdrs[n_hdrs].value = bearer_val;
    n_hdrs += 1u;
  }

  hdrs[n_hdrs].key = (char *)(size_t) "Accept";
  hdrs[n_hdrs].value = (char *)(size_t) "application/json";
  n_hdrs += 1u;

  if (json_body != NULL) {
    hdrs[n_hdrs].key = (char *)(size_t) "Content-Type";
    hdrs[n_hdrs].value = (char *)(size_t) "application/json";
    n_hdrs += 1u;
    req.body = (void *)(size_t)json_body;
    req.body_len = strlen(json_body);
  }

  if (if_match != NULL) {
    hdrs[n_hdrs].key = (char *)(size_t) "If-Match";
    hdrs[n_hdrs].value = (char *)(size_t)if_match;
    n_hdrs += 1u;
  }

  if (if_none_match != NULL && if_none_match[0] != '\0') {
    hdrs[n_hdrs].key = (char *)(size_t) "If-None-Match";
    hdrs[n_hdrs].value = (char *)(size_t)if_none_match;
    n_hdrs += 1u;
  }

  if (force_overwrite == CFC_TRUE) {
    hdrs[n_hdrs].key = (char *)(size_t) "X-Force-Overwrite";
    hdrs[n_hdrs].value = (char *)(size_t) "true";
    n_hdrs += 1u;
  }

  req.headers.headers = hdrs;
  req.headers.count = n_hdrs;
  req.headers.capacity = 8u;

  hrc = http_client_send(sync->http_client, &req, out_res);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_room_http_res_destroy(
        out_res, cfc_room_borrowed_req_destroy(
                     sync->alloc, &req, &hdrs, &bearer_val,
                     cfc_room_sync_transport_err_map(sync, hrc)));
  }
  rc = cfc_room_borrowed_req_destroy(sync->alloc, &req, &hdrs, &bearer_val,
                                     CFC_OK);
  if (*out_res == NULL) {
    return CFC_ERR_NETWORK;
  }
  return rc;
}

/**
 * @brief Executes an HTTP request with pre-flight OAuth2 expiry check and
 * automatic 1-time 401 token refresh + retry.
 * @param sync Non-NULL sync engine handle.
 * @param method HTTP verb.
 * @param url Non-NULL destination URL.
 * @param json_body Optional JSON request body.
 * @param if_match Optional `If-Match` ETag header.
 * @param if_none_match Optional `If-None-Match` ETag header.
 * @param force_overwrite Attach `X-Force-Overwrite: true` when `CFC_TRUE`.
 * @param out_res Non-NULL output receiving `struct HttpResponse *`.
 * @return `CFC_OK` when HTTP response is ready for status handling, or
 * `CFC_ERR_AUTH` / `CFC_ERR_CANCELLED` / `CFC_ERR_NETWORK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_send_authed(
    cfc_room_sync_t *sync, enum HttpMethod method, const char *url,
    const char *json_body, const char *if_match, const char *if_none_match,
    cfc_bool_e force_overwrite, struct HttpResponse **out_res) {
  int64_t now;
  int is_valid;
  cfc_bool_e did_preflight_refresh;
  cfc_error_e rc;

  *out_res = NULL;
  did_preflight_refresh = CFC_FALSE;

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
    rc = cfc_room_http_res_destroy(out_res, CFC_OK);
    rc = cfc_room_sync_refresh_oauth2(sync);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_send_once(sync, method, url, json_body, if_match,
                                 if_none_match, force_overwrite, out_res);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  if ((*out_res)->status_code == 401 || (*out_res)->status_code == 403) {
    return cfc_room_http_res_destroy(out_res, CFC_ERR_AUTH);
  }
  return CFC_OK;
}

/**
 * @brief Builds `<collection_url>/<pk_text>` onto the heap via `sync->alloc`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param out_url Non-NULL output receiving heap URL string.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_item_url(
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

/**
 * @brief Builds `<collection_url>?since=<cursor>` (or `&since=<cursor>` when
 * `collection_url` already contains `'?'`) onto the heap via `sync->alloc`.
 * @param sync Non-NULL sync engine handle.
 * @param cursor Optional cursor string (NULL or `""` duplicates
 * `collection_url`).
 * @param out_url Non-NULL output receiving heap URL string.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_pull_url(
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

/**
 * @brief Extracts a NUL-terminated copy of `res->body` when non-empty and
 * starting with `'{'`, or sets `*out_json = NULL`.
 * @param sync Non-NULL sync engine handle.
 * @param res Non-NULL HTTP response.
 * @param out_json Non-NULL output receiving heap JSON object string or NULL.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_extract_obj_body(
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

/**
 * @brief Upserts `entity` into `sync->dao` with `suppress_outbox = CFC_TRUE`,
 * deleting the old `orig_pk_text` row first if the server reassigned a new PK.
 * @param sync Non-NULL sync engine handle.
 * @param orig_pk_text Original local PK text (may equal new PK).
 * @param entity Non-NULL canonical entity struct to store locally.
 * @param etag Optional server ETag to associate with the clean row.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_store_canonical_entity(
    cfc_room_sync_t *sync, const char *orig_pk_text, const void *entity,
    const char *etag) {
  char new_pk[256];
  cfc_error_e rc;

  rc = cfc_room_sync_extract_pk_text(sync->dao->meta, entity, new_pk,
                                     sizeof(new_pk));
  if (rc != CFC_OK) {
    return rc;
  }
  if (strcmp(orig_pk_text, new_pk) != 0) {
    rc = cfc_room_sync_delete_suppressed(sync, orig_pk_text);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_delete_outbox_row(sync, orig_pk_text);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  rc = cfc_room_sync_upsert_suppressed(sync, entity);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_room_sync_mark_row_clean(sync, new_pk, etag);
}

/* ========================================================================== */
/* Conflict Resolution & Push Phase                                           */
/* ========================================================================== */

/**
 * @brief Evaluates the configured conflict policy between `local_entity` (NULL
 * when `LOCAL_DELETED`) and `server_entity` (NULL when omitted by server).
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Primary key text of conflicting row.
 * @param local_updated_at Outbox `local_updated_at` timestamp.
 * @param local_entity Optional local entity struct pointer.
 * @param server_entity Optional server entity struct pointer.
 * @param out_merged Pre-zeroed buffer of `meta->struct_size` bytes populated on
 * `CFC_RESOLVE_USE_MERGED`.
 * @param out_res Non-NULL output receiving resolution decision.
 * @return `CFC_OK` on success, or percolated custom resolver error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_decide_conflict(
    cfc_room_sync_t *sync, const char *pk_text, int64_t local_updated_at,
    const void *local_entity, const void *server_entity, void *out_merged,
    cfc_room_conflict_resolution_e *out_res) {
  int64_t local_ts;
  int64_t server_ts;

  if (sync->conflict_policy == CFC_CONFLICT_SERVER_WINS) {
    *out_res = CFC_RESOLVE_USE_SERVER;
    return CFC_OK;
  }
  if (sync->conflict_policy == CFC_CONFLICT_CLIENT_WINS) {
    *out_res = CFC_RESOLVE_USE_CLIENT;
    return CFC_OK;
  }
  if (sync->conflict_policy == CFC_CONFLICT_LAST_WRITE_WINS) {
    local_ts =
        cfc_room_calc_entity_updated_at(sync, local_entity, local_updated_at);
    server_ts =
        cfc_room_calc_entity_updated_at(sync, server_entity, (int64_t)0);
    *out_res = (local_ts >= server_ts) ? CFC_RESOLVE_USE_CLIENT
                                       : CFC_RESOLVE_USE_SERVER;
    return CFC_OK;
  }
  return sync->conflict_resolver_fn(sync, pk_text, local_entity, server_entity,
                                    out_merged, sync->conflict_userdata,
                                    out_res);
}

/**
 * @brief Writes a failed-attempt row into `_cfc_room_sync_outbox` with
 * `retries` while preserving `push_err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param retries Retry counter to persist.
 * @param err_msg Human-readable error message.
 * @param push_err Primary push error to preserve.
 * @return Earliest error encountered, or `push_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_record_fail_row_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, int32_t retries, const char *err_msg,
    cfc_error_e push_err) {
  return cfc_room_err_acc_destroy(
      cfc_room_sync_write_outbox_row(sync, item->pk_text, next_state,
                                     item->local_updated_at, item->base_etag,
                                     retries, err_msg),
      push_err);
}

/**
 * @brief Records a failed push attempt on `item->pk_text` in
 * `_cfc_room_sync_outbox` while preserving `push_err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param err_msg Human-readable error message.
 * @param push_err Primary push error to preserve.
 * @return `push_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_fail_outbox_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, const char *err_msg,
    cfc_error_e push_err) {
  cfc_room_sync_outbox_entry_t cur;
  int32_t retries;
  cfc_error_e rc;

  memset(&cur, 0, sizeof(cur));
  retries = 1;
  rc = cfc_room_sync_get_outbox_entry(sync, item->pk_text, &cur);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_sync_record_fail_row_destroy(
        sync, item, next_state, retries, err_msg, push_err);
    return (cfc_error_e)((int)clean_rc + ((int)rc * 0));
  }
  retries = cur.retry_count + 1;
  return cfc_room_sync_record_fail_row_destroy(sync, item, next_state, retries,
                                               err_msg, push_err);
}

/**
 * @brief Sequence-point-safe helper forwarding `*msg_ptr` to
 * `cfc_room_sync_fail_outbox_destroy` after `cfc_error_string` populates it.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state.
 * @param str_rc Return status from `cfc_error_string`.
 * @param msg_ptr Non-NULL pointer to resolved message string pointer.
 * @param err Primary push error code.
 * @return `err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_fail_msg_ptr_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, cfc_error_e str_rc,
    const char *const *msg_ptr, cfc_error_e err) {
  return cfc_room_sync_fail_outbox_destroy(
      sync, item, next_state, *msg_ptr,
      (cfc_error_e)((int)err + ((int)str_rc * 0)));
}

/**
 * @brief Resolves a human-readable message for `err` and records a failed push
 * attempt in `_cfc_room_sync_outbox` while preserving `err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param err Primary push error code.
 * @return `err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_fail_code_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, cfc_error_e err) {
  const char *msg;

  msg = "Push failed";
  return cfc_room_fail_msg_ptr_destroy(sync, item, next_state,
                                       cfc_error_string(err, &msg), &msg, err);
}

/**
 * @brief Finalizes a successful `2xx` HTTP push response (hydrating canonical
 * server body if present and marking the outbox entry clean).
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL pushed outbox work item.
 * @param fallback_entity Optional local/merged entity when server returns 204 /
 * empty body (NULL for `DELETE`).
 * @param res Non-NULL `2xx` HTTP response.
 * @return `CFC_OK` on success, or percolated parse/DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_complete_2xx_push(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    const void *fallback_entity, const struct HttpResponse *res) {
  const char *new_etag;
  char *body_json;
  void *canon_box;
  cfc_error_e rc;

  rc = cfc_room_peek_etag_destroy(&res->headers, &new_etag);

  if (fallback_entity == NULL) {
    return cfc_room_sync_delete_outbox_row(sync, item->pk_text);
  }

  body_json = NULL;
  rc = cfc_room_sync_extract_obj_body(sync, res, &body_json);
  if (rc != CFC_OK) {
    return rc;
  }
  if (body_json == NULL || res->status_code == 204) {
    rc = cfc_room_cstr_destroy(sync->alloc, &body_json, CFC_OK);
    return cfc_room_sync_mark_row_clean(sync, item->pk_text, new_etag);
  }

  canon_box = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &canon_box);
  if (rc != CFC_OK) {
    return cfc_room_cstr_destroy(sync->alloc, &body_json, rc);
  }

  rc = cfc_room_json_entity_from_string(sync->dao->meta, &sync->json_codec,
                                        body_json, canon_box);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &canon_box,
        cfc_room_cstr_destroy(sync->alloc, &body_json, rc));
  }
  rc = cfc_room_cstr_destroy(sync->alloc, &body_json, CFC_OK);

  return cfc_room_entity_box_destroy(
      sync->dao->meta, sync->alloc, &canon_box,
      cfc_room_err_acc_destroy(cfc_room_sync_store_canonical_entity(
                                   sync, item->pk_text, canon_box, new_etag),
                               rc));
}

/**
 * @brief Resolves an HTTP `409 Conflict` / `412 Precondition Failed` response
 * during `cfc_room_sync_push`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL conflicting outbox work item.
 * @param method Original HTTP verb (`POST`, `PUT`, `PATCH`, `DELETE`).
 * @param target_url Target collection or item URL.
 * @param local_entity Optional local entity struct (NULL for `LOCAL_DELETED`).
 * @param local_json Optional serialized local JSON (NULL for `LOCAL_DELETED`).
 * @param conflict_res Non-NULL 409/412 HTTP response.
 * @return `CFC_OK` if resolved, `CFC_ERR_CONFLICT` if marked unresolved, or
 * percolated network/DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_resolve_push_conflict(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    enum HttpMethod method, const char *target_url, const void *local_entity,
    const char *local_json, const struct HttpResponse *conflict_res) {
  const char *srv_etag;
  char *srv_json;
  void *srv_box;
  void *merged_box;
  char *merged_json;
  struct HttpResponse *retry_res;
  enum HttpMethod retry_method;
  const char *force_body;
  const void *force_entity;
  cfc_room_conflict_resolution_e decision;
  cfc_error_e rc;

  rc = cfc_room_peek_etag_destroy(&conflict_res->headers, &srv_etag);

  srv_json = NULL;
  rc = cfc_room_sync_extract_obj_body(sync, conflict_res, &srv_json);
  if (rc != CFC_OK) {
    return rc;
  }

  srv_box = NULL;
  if (srv_json != NULL) {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &srv_box);
    if (rc != CFC_OK) {
      return cfc_room_cstr_destroy(sync->alloc, &srv_json, rc);
    }
    rc = cfc_room_json_entity_from_string(sync->dao->meta, &sync->json_codec,
                                          srv_json, srv_box);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &srv_box,
          cfc_room_cstr_destroy(sync->alloc, &srv_json, rc));
    }
    rc = cfc_room_cstr_destroy(sync->alloc, &srv_json, CFC_OK);
  }

  merged_box = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &merged_box);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &srv_box,
                                       rc);
  }

  decision = CFC_RESOLVE_UNRESOLVED;
  rc = cfc_room_sync_decide_conflict(sync, item->pk_text,
                                     item->local_updated_at, local_entity,
                                     srv_box, merged_box, &decision);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &srv_box,
        cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &merged_box,
                                    rc));
  }

  if (decision == CFC_RESOLVE_UNRESOLVED) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &srv_box,
        cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &merged_box,
            cfc_room_sync_fail_outbox_destroy(sync, item, CFC_SYNC_CONFLICT,
                                              "HTTP 409 Conflict",
                                              CFC_ERR_CONFLICT)));
  }

  if (decision == CFC_RESOLVE_USE_SERVER) {
    if (srv_box != NULL) {
      rc = cfc_room_sync_store_canonical_entity(sync, item->pk_text, srv_box,
                                                srv_etag);
      if (rc != CFC_OK) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &srv_box,
            cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                        &merged_box, rc));
      }
    } else {
      rc = cfc_room_sync_delete_suppressed(sync, item->pk_text);
      if (rc != CFC_OK) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &srv_box,
            cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                        &merged_box, rc));
      }
      rc = cfc_room_invalidation_notify_table(sync->dao->db,
                                              sync->dao->meta->name);
      if (rc != CFC_OK) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &srv_box,
            cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                        &merged_box, rc));
      }
      rc = cfc_room_sync_delete_outbox_row(sync, item->pk_text);
      if (rc != CFC_OK) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &srv_box,
            cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                        &merged_box, rc));
      }
    }
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &srv_box,
        cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &merged_box,
                                    CFC_OK));
  }

  merged_json = NULL;
  if (decision == CFC_RESOLVE_USE_MERGED) {
    rc = cfc_room_json_entity_to_string(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, merged_box, &merged_json);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &srv_box,
          cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &merged_box,
                                      rc));
    }
    rc = cfc_room_sync_store_canonical_entity(sync, item->pk_text, merged_box,
                                              NULL);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &srv_box,
          cfc_room_entity_box_destroy(
              sync->dao->meta, sync->alloc, &merged_box,
              cfc_room_cstr_destroy(sync->alloc, &merged_json, rc)));
    }
    retry_method = (method == HTTP_DELETE) ? HTTP_PUT : method;
    force_body = merged_json;
    force_entity = merged_box;
  } else {
    retry_method = method;
    force_body = local_json;
    force_entity = local_entity;
  }

  retry_res = NULL;
  rc = cfc_room_sync_send_authed(sync, retry_method, target_url, force_body,
                                 NULL, NULL, CFC_TRUE, &retry_res);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &srv_box,
        cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &merged_box,
            cfc_room_sync_fail_outbox_destroy(
                sync, item, item->sync_state, "Force push transport failed",
                cfc_room_cstr_destroy(sync->alloc, &merged_json, rc))));
  }
  rc = cfc_room_cstr_destroy(sync->alloc, &merged_json, CFC_OK);

  if ((retry_res->status_code >= 200 && retry_res->status_code < 300) ||
      (retry_method == HTTP_DELETE && retry_res->status_code == 404)) {
    rc = cfc_room_sync_complete_2xx_push(sync, item, force_entity, retry_res);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &srv_box,
          cfc_room_entity_box_destroy(
              sync->dao->meta, sync->alloc, &merged_box,
              cfc_room_http_res_destroy(&retry_res, rc)));
    }
  } else {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &srv_box,
        cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &merged_box,
            cfc_room_http_res_destroy(
                &retry_res,
                cfc_room_sync_fail_outbox_destroy(
                    sync, item, item->sync_state, "Force push HTTP error",
                    cfc_room_http_err_map(C_ABSTRACT_HTTP_SUCCESS,
                                          retry_res->status_code)))));
  }
  return cfc_room_entity_box_destroy(
      sync->dao->meta, sync->alloc, &srv_box,
      cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &merged_box,
          cfc_room_http_res_destroy(&retry_res, CFC_OK)));
}

/**
 * @brief Pushes a single queued `cfc_room_outbox_work_item_t` to the remote
 * REST endpoint.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL dirty outbox item.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_push_one(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item) {
  void *local_box;
  char *json_body;
  char *item_url;
  const char *target_url;
  const char *if_match;
  enum HttpMethod method;
  struct HttpResponse *res;
  cfc_error_e rc;

  local_box = NULL;
  json_body = NULL;
  item_url = NULL;
  if_match = NULL;

  if (item->sync_state == CFC_SYNC_LOCAL_DELETED) {
    method = HTTP_DELETE;
    rc = cfc_room_sync_build_item_url(sync, item->pk_text, &item_url);
    if (rc != CFC_OK) {
      return rc;
    }
    target_url = item_url;
    if_match = item->base_etag;
  } else {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &local_box);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_load_local_by_pk(sync->dao, item->pk_text, local_box);
    if (rc != CFC_OK) {
      if (rc == CFC_ERR_NOT_FOUND) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &local_box,
            cfc_room_sync_delete_outbox_row(
                sync,
                (const char *)((const char *)item->pk_text + ((int)rc * 0))));
      }
      return cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                         &local_box, rc);
    }

    rc = cfc_room_json_entity_to_string(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, local_box, &json_body);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                         &local_box, rc);
    }

    if (item->sync_state == CFC_SYNC_LOCAL_CREATED) {
      method = HTTP_POST;
      target_url = sync->collection_url;
    } else {
      method =
          (sync->use_patch_for_updates == CFC_TRUE) ? HTTP_PATCH : HTTP_PUT;
      rc = cfc_room_sync_build_item_url(sync, item->pk_text, &item_url);
      if (rc != CFC_OK) {
        return cfc_room_entity_box_destroy(
            sync->dao->meta, sync->alloc, &local_box,
            cfc_room_cstr_destroy(sync->alloc, &json_body, rc));
      }
      target_url = item_url;
      if_match = item->base_etag;
    }
  }

  res = NULL;
  rc = cfc_room_sync_send_authed(sync, method, target_url, json_body, if_match,
                                 NULL, CFC_FALSE, &res);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &local_box,
        cfc_room_cstr_destroy(
            sync->alloc, &json_body,
            cfc_room_cstr_destroy(sync->alloc, &item_url,
                                  cfc_room_sync_fail_code_destroy(
                                      sync, item, item->sync_state, rc))));
  }

  if ((res->status_code >= 200 && res->status_code < 300) ||
      (method == HTTP_DELETE && res->status_code == 404)) {
    rc = cfc_room_sync_complete_2xx_push(sync, item, local_box, res);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &local_box,
          cfc_room_cstr_destroy(
              sync->alloc, &json_body,
              cfc_room_cstr_destroy(sync->alloc, &item_url,
                                    cfc_room_http_res_destroy(&res, rc))));
    }
  } else if (res->status_code == 409 || res->status_code == 412) {
    rc = cfc_room_sync_resolve_push_conflict(sync, item, method, target_url,
                                             local_box, json_body, res);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &local_box,
          cfc_room_cstr_destroy(
              sync->alloc, &json_body,
              cfc_room_cstr_destroy(sync->alloc, &item_url,
                                    cfc_room_http_res_destroy(&res, rc))));
    }
  } else {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &local_box,
        cfc_room_cstr_destroy(
            sync->alloc, &json_body,
            cfc_room_cstr_destroy(
                sync->alloc, &item_url,
                cfc_room_http_res_destroy(
                    &res, cfc_room_sync_fail_code_destroy(
                              sync, item, item->sync_state,
                              cfc_room_http_err_map(C_ABSTRACT_HTTP_SUCCESS,
                                                    res->status_code))))));
  }

  return cfc_room_entity_box_destroy(
      sync->dao->meta, sync->alloc, &local_box,
      cfc_room_cstr_destroy(
          sync->alloc, &json_body,
          cfc_room_cstr_destroy(sync->alloc, &item_url,
                                cfc_room_http_res_destroy(&res, CFC_OK))));
}

/**
 * @brief Collects all pending pushable outbox entries (`CREATED`, `UPDATED`,
 * `DELETED`) for `sync`'s table.
 * @param sync Non-NULL sync engine handle.
 * @param out_items Non-NULL output receiving heap work items array (or NULL).
 * @param out_count Non-NULL output receiving number of collected items.
 * @return `CFC_OK` on success, or percolated DB/OOM error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_collect_outbox(
    cfc_room_sync_t *sync, cfc_room_outbox_work_item_t **out_items,
    size_t *out_count) {
  static const char *k_sql =
      "SELECT pk_text, sync_state, local_updated_at, base_etag "
      "FROM _cfc_room_sync_outbox "
      "WHERE table_name = ? AND sync_state IN (1, 2, 3) "
      "ORDER BY local_updated_at ASC, pk_text ASC";
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_room_outbox_work_item_t *items;
  size_t count;
  size_t cap;
  size_t new_cap;
  void *arr_raw;
  int has_row;
  int is_null_flag;
  const char *pk_col;
  const char *etag_col;
  int32_t st_i32;
  int64_t ts_i64;
  cfc_error_e tmp;
  cfc_error_e rc;

  *out_items = NULL;
  *out_count = 0u;
  items = NULL;
  count = 0u;
  cap = 0u;

  orm_db = sync->dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, k_sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  orm_rc = orm_db->vtable->bind_string(q, 1, sync->dao->meta->name);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_stmt_fin_destroy(orm_db, q,
                                     cfc_room_orm_err_ex(orm_rc, &tmp));
  }

  for (;;) {
    has_row = 0;
    orm_rc = orm_db->vtable->step(q, &has_row);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count,
                                      cfc_room_orm_err_ex(orm_rc, &tmp)));
    }
    if (has_row == 0) {
      break;
    }

    if (count == cap) {
      new_cap = (cap == 0u) ? 4u : (cap * 2u);
      rc = cfc_alloc_realloc(sync->alloc, items,
                             new_cap * sizeof(cfc_room_outbox_work_item_t),
                             &arr_raw);
      if (rc != CFC_OK) {
        cfc_error_e clean_rc;
        clean_rc = cfc_room_stmt_fin_destroy(
            orm_db, q,
            cfc_room_work_items_destroy(sync->alloc, &items, count, rc));
        return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
      }
      items = (cfc_room_outbox_work_item_t *)arr_raw;
      cap = new_cap;
    }

    memset(&items[count], 0, sizeof(items[count]));
    pk_col = NULL;
    orm_rc = orm_db->vtable->get_string(q, 0, &pk_col);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count,
                                      cfc_room_orm_err_ex(orm_rc, &tmp)));
    }
    st_i32 = 0;
    orm_rc = orm_db->vtable->get_int32(q, 1, &st_i32);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count,
                                      cfc_room_orm_err_ex(orm_rc, &tmp)));
    }
    ts_i64 = (int64_t)0;
    orm_rc = orm_db->vtable->get_int64(q, 2, &ts_i64);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count,
                                      cfc_room_orm_err_ex(orm_rc, &tmp)));
    }

    etag_col = NULL;
    is_null_flag = 1;
    orm_rc = orm_db->vtable->is_null(q, 3, &is_null_flag);
    if (orm_rc != C_ORM_OK) {
      return cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count,
                                      cfc_room_orm_err_ex(orm_rc, &tmp)));
    }
    if (is_null_flag == 0) {
      orm_rc = orm_db->vtable->get_string(q, 3, &etag_col);
      if (orm_rc != C_ORM_OK) {
        return cfc_room_stmt_fin_destroy(
            orm_db, q,
            cfc_room_work_items_destroy(sync->alloc, &items, count,
                                        cfc_room_orm_err_ex(orm_rc, &tmp)));
      }
    }

    rc = cfc_strdup(sync->alloc, pk_col, &items[count].pk_text);
    if (rc != CFC_OK) {
      cfc_error_e clean_rc;
      clean_rc = cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count, rc));
      return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
    }
    items[count].sync_state = (cfc_room_sync_state_e)st_i32;
    items[count].local_updated_at = ts_i64;
    count += 1u;

    rc = cfc_room_sync_opt_strdup(sync->alloc, etag_col,
                                  &items[count - 1u].base_etag);
    if (rc != CFC_OK) {
      cfc_error_e clean_rc;
      clean_rc = cfc_room_stmt_fin_destroy(
          orm_db, q,
          cfc_room_work_items_destroy(sync->alloc, &items, count, rc));
      return (cfc_error_e)((int)rc + ((int)clean_rc - (int)rc));
    }
  }

  rc = cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
  if (rc != CFC_OK) {
    return cfc_room_work_items_destroy(sync->alloc, &items, count, rc);
  }
  *out_items = items;
  *out_count = count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_push(cfc_room_sync_t *sync) {
  cfc_room_outbox_work_item_t *items;
  size_t count;
  size_t i;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    return cfc_room_sync_record_err_destroy(sync, rc);
  }

  items = NULL;
  count = 0u;
  rc = cfc_room_sync_collect_outbox(sync, &items, &count);
  if (rc != CFC_OK) {
    return cfc_room_sync_record_err_destroy(sync, rc);
  }

  for (i = 0u; i < count; ++i) {
    rc = cfc_room_sync_check_cancel(sync);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_sync_refresh_pending_destroy(
                    sync, cfc_room_work_items_destroy(sync->alloc, &items,
                                                      count, rc)));
    }
    rc = cfc_room_sync_push_one(sync, &items[i]);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_sync_refresh_pending_destroy(
                    sync, cfc_room_work_items_destroy(sync->alloc, &items,
                                                      count, rc)));
    }
  }

  rc = cfc_room_work_items_destroy(sync->alloc, &items, count, CFC_OK);
  rc = cfc_room_sync_refresh_pending_destroy(sync, rc);
  return cfc_room_sync_record_err_destroy(sync, rc);
}

/* ========================================================================== */
/* Pull Phase, Remote Entity Hydration & Bidirectional Run                    */
/* ========================================================================== */

/**
 * @brief Evaluates a pulled remote entity against `_cfc_room_sync_outbox` for
 * `pk_text`, updating the outbox state if server/merged wins and telling the
 * caller whether/which entity to stage into the batch upsert buffer.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text of `remote_entity`.
 * @param remote_entity Non-NULL hydrated remote entity struct.
 * @param etag Optional server ETag for clean rows.
 * @param out_merged Pre-zeroed buffer of `meta->struct_size` bytes used when
 * `CFC_RESOLVE_USE_MERGED` is selected.
 * @param out_use_merged Non-NULL output set to `CFC_TRUE` if `out_merged`
 * should be upserted instead of `remote_entity`.
 * @param out_should_upsert Non-NULL output set to `CFC_TRUE` if the row should
 * be upserted locally.
 * @return `CFC_OK` on success, `CFC_ERR_CONFLICT` on unresolved custom
 * conflict, or percolated DB/OOM error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_filter_pulled_row(
    cfc_room_sync_t *sync, const char *pk_text, const void *remote_entity,
    const char *etag, void *out_merged, cfc_bool_e *out_use_merged,
    cfc_bool_e *out_should_upsert) {
  cfc_room_sync_outbox_entry_t cur;
  void *local_box;
  const void *local_ptr;
  cfc_room_conflict_resolution_e decision;
  cfc_error_e rc;

  *out_use_merged = CFC_FALSE;
  *out_should_upsert = CFC_TRUE;

  memset(&cur, 0, sizeof(cur));
  rc = cfc_room_sync_get_outbox_entry(sync, pk_text, &cur);
  if (rc != CFC_OK) {
    if (rc != CFC_ERR_NOT_FOUND) {
      return rc;
    }
    return cfc_room_sync_mark_row_clean(sync, pk_text, etag);
  }
  if (cur.sync_state == CFC_SYNC_CLEAN) {
    return cfc_room_sync_mark_row_clean(sync, pk_text, etag);
  }

  local_box = NULL;
  local_ptr = NULL;
  if (cur.sync_state != CFC_SYNC_LOCAL_DELETED) {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &local_box);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_load_local_by_pk(sync->dao, pk_text, local_box);
    if (rc != CFC_OK && rc != CFC_ERR_NOT_FOUND) {
      return cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc,
                                         &local_box, rc);
    }
    if (rc == CFC_OK) {
      local_ptr = local_box;
    }
  }

  decision = CFC_RESOLVE_UNRESOLVED;
  rc = cfc_room_sync_decide_conflict(sync, pk_text, cur.local_updated_at,
                                     local_ptr, remote_entity, out_merged,
                                     &decision);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &local_box,
                                       rc);
  }
  rc = cfc_room_entity_box_destroy(sync->dao->meta, sync->alloc, &local_box,
                                   CFC_OK);

  if (decision == CFC_RESOLVE_USE_SERVER) {
    *out_should_upsert = CFC_TRUE;
    return cfc_room_sync_mark_row_clean(sync, pk_text, etag);
  }
  if (decision == CFC_RESOLVE_USE_CLIENT) {
    *out_should_upsert = CFC_FALSE;
    return CFC_OK;
  }
  if (decision == CFC_RESOLVE_USE_MERGED) {
    *out_use_merged = CFC_TRUE;
    *out_should_upsert = CFC_TRUE;
    return cfc_room_sync_write_outbox_row(sync, pk_text, CFC_SYNC_LOCAL_UPDATED,
                                          cur.local_updated_at, cur.base_etag,
                                          0, NULL);
  }

  *out_should_upsert = CFC_FALSE;
  return cfc_room_err_acc_destroy(
      cfc_room_sync_write_outbox_row(
          sync, pk_text, CFC_SYNC_CONFLICT, cur.local_updated_at, cur.base_etag,
          cur.retry_count + 1, "Pull conflict with dirty local row"),
      CFC_ERR_CONFLICT);
}

/**
 * @brief Applies a single pulled page inside a Room transaction using
 * `c_orm_upsert_batch` and updates `_cfc_room_sync_cursor`.
 * @param sync Non-NULL sync engine handle.
 * @param items Non-NULL parsed remote entity collection.
 * @param next_cursor Optional next pagination cursor (or current cursor).
 * @param etag Optional response ETag string.
 * @return `CFC_OK` on commit, or percolated conflict/DB error (auto-rolled
 * back).
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_apply_pull_page(
    cfc_room_sync_t *sync, const cfc_room_array_t *items,
    const char *next_cursor, const char *etag) {
  const c_orm_table_meta_t *meta;
  cfc_room_db_t *db;
  void *batch_buf;
  size_t batch_count;
  void *merged_box;
  size_t i;
  const void *elem;
  void *dst_slot;
  char pk_buf[256];
  cfc_bool_e use_merged;
  cfc_bool_e should_upsert;
  cfc_bool_e did_mutate;
  int64_t now;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;

  meta = sync->dao->meta;
  db = sync->dao->db;
  did_mutate = CFC_FALSE;

  batch_buf = NULL;
  batch_count = 0u;
  if (items->length > 0u) {
    rc = cfc_alloc_calloc(sync->alloc, items->length, meta->struct_size,
                          &batch_buf);
    if (rc != CFC_OK) {
      return rc;
    }

    merged_box = NULL;
    rc = cfc_alloc_calloc(sync->alloc, 1u, meta->struct_size, &merged_box);
    if (rc != CFC_OK) {
      return cfc_room_free_acc_destroy(sync->alloc, &batch_buf, rc);
    }

    for (i = 0u; i < items->length; ++i) {
      elem =
          (const void *)((const char *)items->data + (i * meta->struct_size));
      rc = cfc_room_sync_extract_pk_text(meta, elem, pk_buf, sizeof(pk_buf));
      if (rc != CFC_OK) {
        return cfc_room_free_acc_destroy(
            sync->alloc, &batch_buf,
            cfc_room_entity_box_destroy(meta, sync->alloc, &merged_box, rc));
      }

      memset(merged_box, 0, meta->struct_size);
      use_merged = CFC_FALSE;
      should_upsert = CFC_FALSE;
      rc = cfc_room_sync_filter_pulled_row(sync, pk_buf, elem, NULL, merged_box,
                                           &use_merged, &should_upsert);
      if (rc != CFC_OK) {
        return cfc_room_free_acc_destroy(
            sync->alloc, &batch_buf,
            cfc_room_entity_box_destroy(meta, sync->alloc, &merged_box, rc));
      }

      if (use_merged == CFC_TRUE) {
        orm_rc = c_orm_upsert(db->orm_db, meta, merged_box);
        if (orm_rc != C_ORM_OK) {
          return cfc_room_free_acc_destroy(
              sync->alloc, &batch_buf,
              cfc_room_entity_box_destroy(meta, sync->alloc, &merged_box,
                                          cfc_room_orm_err_ex(orm_rc, &tmp)));
        }
        rc = cfc_room_clear_entity_fields_destroy(meta, merged_box, CFC_OK);
        did_mutate = CFC_TRUE;
      } else if (should_upsert == CFC_TRUE) {
        dst_slot =
            (void *)((char *)batch_buf + (batch_count * meta->struct_size));
        memcpy(dst_slot, elem, meta->struct_size);
        batch_count += 1u;
      }
    }

    rc = cfc_room_entity_box_destroy(meta, sync->alloc, &merged_box, CFC_OK);

    if (batch_count > 0u) {
      if (db->tx_depth == 0u) {
        orm_rc =
            c_orm_upsert_batch(db->orm_db, meta, batch_buf, batch_count, 0u);
        if (orm_rc != C_ORM_OK) {
          return cfc_room_free_acc_destroy(sync->alloc, &batch_buf,
                                           cfc_room_orm_err_ex(orm_rc, &tmp));
        }
      } else {
        for (i = 0u; i < batch_count; ++i) {
          dst_slot = (void *)((char *)batch_buf + (i * meta->struct_size));
          orm_rc = c_orm_upsert(db->orm_db, meta, dst_slot);
          if (orm_rc != C_ORM_OK) {
            return cfc_room_free_acc_destroy(sync->alloc, &batch_buf,
                                             cfc_room_orm_err_ex(orm_rc, &tmp));
          }
        }
      }
      did_mutate = CFC_TRUE;
    }
    rc = cfc_room_free_acc_destroy(sync->alloc, &batch_buf, CFC_OK);
  }

  now = (int64_t)0;
  rc = cfc_room_sync_now(sync, &now);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_save_cursor(sync, next_cursor, etag, now);
  if (rc != CFC_OK) {
    return rc;
  }

  if (did_mutate == CFC_TRUE) {
    return cfc_room_invalidation_notify_table(db, meta->name);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_pull(cfc_room_sync_t *sync) {
  char cur_cursor[256];
  char cur_etag[128];
  size_t page;
  char *pull_url;
  struct HttpResponse *res;
  const char *res_etag;
  const char *effective_etag;
  const char *effective_cursor;
  void *body_raw;
  char *body_str;
  cfc_room_array_t items;
  char *next_cursor;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    return cfc_room_sync_record_err_destroy(sync, rc);
  }

  rc = cfc_room_sync_get_cursor(sync, cur_cursor, sizeof(cur_cursor), cur_etag,
                                sizeof(cur_etag), NULL);
  if (rc != CFC_OK) {
    return cfc_room_sync_record_err_destroy(sync, rc);
  }

  for (page = 0u; page < sync->max_pull_pages; ++page) {
    rc = cfc_room_sync_check_cancel(sync);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(sync, rc);
    }

    pull_url = NULL;
    rc = cfc_room_sync_build_pull_url(sync, cur_cursor, &pull_url);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(sync, rc);
    }

    res = NULL;
    rc = cfc_room_sync_send_authed(sync, HTTP_GET, pull_url, NULL, NULL,
                                   (page == 0u) ? cur_etag : NULL, CFC_FALSE,
                                   &res);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_cstr_destroy(sync->alloc, &pull_url, rc));
    }
    rc = cfc_room_cstr_destroy(sync->alloc, &pull_url, CFC_OK);

    if (res->status_code == 304) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_http_res_destroy(&res, CFC_OK));
    }

    if (res->status_code < 200 || res->status_code >= 300) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_http_res_destroy(
                    &res, cfc_room_http_err_map(C_ABSTRACT_HTTP_SUCCESS,
                                                res->status_code)));
    }

    rc = cfc_room_peek_etag_destroy(&res->headers, &res_etag);

    if (res->body == NULL || res->body_len == 0u) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_http_res_destroy(&res, CFC_ERR_PARSE));
    }

    rc = cfc_alloc_malloc(sync->alloc, res->body_len + 1u, &body_raw);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_http_res_destroy(&res, rc));
    }
    body_str = (char *)body_raw;
    memcpy(body_str, res->body, res->body_len);
    body_str[res->body_len] = '\0';

    memset(&items, 0, sizeof(items));
    next_cursor = NULL;
    rc = cfc_room_json_parse_collection(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, body_str, &items,
                                        &next_cursor);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync,
          cfc_room_http_res_destroy(
              &res, cfc_room_cstr_destroy(sync->alloc, &next_cursor,
                                          cfc_room_free_acc_destroy(
                                              sync->alloc, &body_raw, rc))));
    }
    rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, CFC_OK);

    effective_cursor = (next_cursor != NULL) ? next_cursor : cur_cursor;
    effective_etag = (res_etag != NULL) ? res_etag : cur_etag;

    rc = cfc_room_sync_apply_pull_page(sync, &items, effective_cursor,
                                       effective_etag);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync, cfc_room_sync_refresh_pending_destroy(
                    sync, cfc_room_http_res_destroy(
                              &res, cfc_room_cstr_destroy(
                                        sync->alloc, &next_cursor,
                                        cfc_room_sync_arr_destroy(
                                            sync->dao->meta, &items, rc)))));
    }
    rc = cfc_room_sync_arr_destroy(sync->dao->meta, &items, CFC_OK);

    if (res_etag != NULL) {
      rc = cfc_strcpy_s(cur_etag, sizeof(cur_etag), res_etag);
      if (rc != CFC_OK) {
        return cfc_room_sync_record_err_destroy(
            sync, cfc_room_sync_refresh_pending_destroy(
                      sync, cfc_room_http_res_destroy(
                                &res, cfc_room_cstr_destroy(
                                          sync->alloc, &next_cursor, rc))));
      }
    }
    rc = cfc_room_http_res_destroy(&res, CFC_OK);

    if (next_cursor == NULL || strcmp(next_cursor, cur_cursor) == 0) {
      rc = cfc_room_cstr_destroy(sync->alloc, &next_cursor, CFC_OK);
      break;
    }

    rc = cfc_strcpy_s(cur_cursor, sizeof(cur_cursor), next_cursor);
    if (rc != CFC_OK) {
      return cfc_room_sync_record_err_destroy(
          sync,
          cfc_room_sync_refresh_pending_destroy(
              sync, cfc_room_cstr_destroy(sync->alloc, &next_cursor, rc)));
    }
    rc = cfc_room_cstr_destroy(sync->alloc, &next_cursor, CFC_OK);
  }

  return cfc_room_sync_record_err_destroy(
      sync, cfc_room_sync_refresh_pending_destroy(sync, CFC_OK));
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_run(cfc_room_sync_t *sync) {
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_room_sync_emit_syncing(sync, CFC_TRUE);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_room_sync_push(sync);
  if (rc != CFC_OK) {
    return cfc_room_sync_clear_syncing_destroy(sync, rc);
  }
  rc = cfc_room_sync_pull(sync);
  if (rc != CFC_OK) {
    return cfc_room_sync_clear_syncing_destroy(sync, rc);
  }
  return cfc_room_sync_clear_syncing_destroy(sync, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_sync(cfc_room_dao_t *dao,
                                             struct HttpClient *http_client,
                                             const char *sync_url) {
  cfc_room_sync_config_t cfg;
  cfc_room_sync_t *tmp_sync;
  char *saved_url;
  char *dup_url;
  struct HttpClient *saved_client;
  cfc_error_e rc;

  if (dao == NULL || dao->db == NULL || http_client == NULL ||
      sync_url == NULL || sync_url[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  if (dao->sync != NULL) {
    dup_url = NULL;
    rc = cfc_strdup(dao->sync->alloc, sync_url, &dup_url);
    if (rc != CFC_OK) {
      return rc;
    }
    saved_client = dao->sync->http_client;
    saved_url = dao->sync->collection_url;
    dao->sync->http_client = http_client;
    dao->sync->collection_url = dup_url;
    rc = cfc_room_sync_run(dao->sync);
    if (rc != CFC_OK) {
      dao->sync->http_client = saved_client;
      dao->sync->collection_url = saved_url;
      return cfc_room_cstr_destroy(dao->sync->alloc, &dup_url, rc);
    }
    dao->sync->http_client = saved_client;
    dao->sync->collection_url = saved_url;
    return cfc_room_cstr_destroy(dao->sync->alloc, &dup_url, CFC_OK);
  }

  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = http_client;
  cfg.collection_url = sync_url;
  cfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;

  tmp_sync = NULL;
  rc = cfc_room_sync_create(dao, &cfg, &tmp_sync);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_run(tmp_sync);
  if (rc != CFC_OK) {
    return cfc_room_tmp_sync_destroy(&tmp_sync, rc);
  }
  return cfc_room_tmp_sync_destroy(&tmp_sync, CFC_OK);
}

/* ========================================================================== */
/* Internal Real-Time Helpers Used by room_sync_realtime.c                    */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_room_sync_apply_remote_entity(
    cfc_room_sync_t *sync, const void *remote_entity, const char *etag) {
  char pk_buf[256];
  void *merged_box;
  cfc_bool_e use_merged;
  cfc_bool_e should_upsert;
  const void *target_entity;
  cfc_error_e rc;

  rc = cfc_room_sync_extract_pk_text(sync->dao->meta, remote_entity, pk_buf,
                                     sizeof(pk_buf));
  if (rc != CFC_OK) {
    return rc;
  }

  merged_box = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &merged_box);
  if (rc != CFC_OK) {
    return rc;
  }

  use_merged = CFC_FALSE;
  should_upsert = CFC_FALSE;
  rc = cfc_room_sync_filter_pulled_row(sync, pk_buf, remote_entity, etag,
                                       merged_box, &use_merged, &should_upsert);
  if (rc != CFC_OK) {
    return cfc_room_entity_box_destroy(
        sync->dao->meta, sync->alloc, &merged_box,
        cfc_room_sync_refresh_pending_destroy(sync, rc));
  }

  if (should_upsert == CFC_TRUE) {
    target_entity = (use_merged == CFC_TRUE) ? merged_box : remote_entity;
    rc = cfc_room_sync_upsert_suppressed(sync, target_entity);
    if (rc != CFC_OK) {
      return cfc_room_entity_box_destroy(
          sync->dao->meta, sync->alloc, &merged_box,
          cfc_room_sync_refresh_pending_destroy(sync, rc));
    }
  }

  return cfc_room_entity_box_destroy(
      sync->dao->meta, sync->alloc, &merged_box,
      cfc_room_sync_refresh_pending_destroy(sync, CFC_OK));
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_apply_remote_delete(cfc_room_sync_t *sync, const char *pk_text) {
  cfc_room_sync_state_e st;
  cfc_error_e rc;

  st = CFC_SYNC_CLEAN;
  rc = cfc_room_sync_get_row_state(sync, pk_text, &st);
  if (rc != CFC_OK) {
    return rc;
  }

  if (st != CFC_SYNC_CLEAN &&
      sync->conflict_policy != CFC_CONFLICT_SERVER_WINS) {
    return CFC_OK;
  }

  rc = cfc_room_sync_delete_suppressed(sync, pk_text);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_delete_outbox_row(sync, pk_text);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_refresh_pending_signal(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_room_invalidation_notify_table(sync->dao->db,
                                            sync->dao->meta->name);
}
