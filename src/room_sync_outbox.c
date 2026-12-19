/**
 * @file room_sync_outbox.c
 * @brief Room offline-first sync SQLite `_cfc_room_sync_outbox` and
 * `_cfc_room_sync_cursor` metadata operations, mutation coalescing, PK
 * introspection, reactive telemetry helpers, and DAO mutation hooks.
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "c_orm_api.h"
#include "c_orm_oauth2.h"
#include "cfc/string_safe.h"
#include "room_sync_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Outbox SQLite & Array Teardown Helpers                                     */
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

CFC_NO_DISCARD cfc_error_e cfc_room_work_items_destroy(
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_opt_strdup(
    const cfc_allocator_t *alloc, const char *src, char **out_dup) {
  *out_dup = NULL;
  if (src == NULL || src[0] == '\0') {
    return CFC_OK;
  }
  return cfc_strdup(alloc, src, out_dup);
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_find_pk_col(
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_load_local_by_pk(cfc_room_dao_t *dao,
                                                          const char *pk_text,
                                                          void *out_entity) {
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_delete_local_raw(cfc_room_dao_t *dao,
                                                          const char *pk_text) {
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_now(const cfc_room_sync_t *sync,
                                             int64_t *out_now) {
  *out_now = (int64_t)0;
  if (sync->clock_fn != NULL) {
    return sync->clock_fn(sync->clock_userdata, out_now);
  }
  return cfc_room_now_default_destroy(out_now);
}

/* ========================================================================== */
/* Reactive Telemetry Signal Helpers                                          */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_room_sync_emit_syncing(cfc_room_sync_t *sync,
                                                      cfc_bool_e is_syncing) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = ((int)(sync != NULL) * 0) + ((int)is_syncing * 0);
  return (cfc_error_e)((int)CFC_OK + zero_mask);
#else
  return cfc_signal_bool_set(sync->is_syncing_signal, is_syncing);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_clear_syncing_destroy(
    cfc_room_sync_t *sync, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_sync_emit_syncing(sync, CFC_FALSE),
                                  prev_err);
}

CFC_NO_DISCARD cfc_error_e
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_refresh_pending_destroy(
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_check(const cfc_room_sync_t *sync) {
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

  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_string(q, 2, pk_text),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (has_row == 0) {
    rc = CFC_ERR_NOT_FOUND;
    goto cleanup;
  }

  st_i32 = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_int32(q, 0, &st_i32),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  out_entry->sync_state = (cfc_room_sync_state_e)st_i32;

  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->get_int64(q, 1, &out_entry->local_updated_at), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  is_null_flag = 1;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->is_null(q, 2, &is_null_flag),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (is_null_flag == 0) {
    s_col = NULL;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 2, &s_col),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_copy_trunc_destroy(out_entry->base_etag,
                                     sizeof(out_entry->base_etag), s_col);
  }

  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->get_int32(q, 3, &out_entry->retry_count), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  is_null_flag = 1;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->is_null(q, 4, &is_null_flag),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (is_null_flag == 0) {
    s_col = NULL;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 4, &s_col),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_copy_trunc_destroy(out_entry->last_error,
                                     sizeof(out_entry->last_error), s_col);
  }
  rc = CFC_OK;

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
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

CFC_NO_DISCARD cfc_error_e cfc_room_sync_write_outbox_row(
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

  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_string(q, 2, pk_text),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_int32(q, 3, (int32_t)state), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_int64(q, 4, updated_at),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 5, base_etag);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_int32(q, 6, retry_count),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 7, last_error);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_outbox_row(cfc_room_sync_t *sync, const char *pk_text) {
  static const char *k_sql = "DELETE FROM _cfc_room_sync_outbox WHERE "
                             "table_name = ? AND pk_text = ?";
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
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_string(q, 2, pk_text),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_mark_row_clean(cfc_room_sync_t *sync,
                                                        const char *pk_text,
                                                        const char *etag) {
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
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (has_row != 0) {
    cnt_val = (int64_t)0;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_int64(q, 0, &cnt_val),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (cnt_val > (int64_t)0) {
      *out_count = (size_t)cnt_val;
    }
  }

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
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
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (has_row == 0) {
    rc = CFC_OK;
    goto cleanup;
  }

  if (out_cursor_buf != NULL) {
    is_null_flag = 1;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->is_null(q, 0, &is_null_flag),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (is_null_flag == 0) {
      s_col = NULL;
      rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 0, &s_col),
                                    CFC_OK);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_strcpy_s(out_cursor_buf, cursor_buf_cap, s_col);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  if (out_etag_buf != NULL) {
    is_null_flag = 1;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->is_null(q, 1, &is_null_flag),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (is_null_flag == 0) {
      s_col = NULL;
      rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 1, &s_col),
                                    CFC_OK);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_strcpy_s(out_etag_buf, etag_buf_cap, s_col);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  if (out_last_synced_at != NULL) {
    rc = cfc_room_orm_acc_destroy(
        orm_db->vtable->get_int64(q, 2, out_last_synced_at), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = CFC_OK;

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_save_cursor(cfc_room_sync_t *sync,
                                                     const char *cursor,
                                                     const char *etag,
                                                     int64_t synced_at) {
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
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 2, cursor);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_bind_opt_str(orm_db, q, 3, etag);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->bind_int64(q, 4, synced_at),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  has_row = 0;
  rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  return cfc_room_stmt_fin_destroy(orm_db, q, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_collect_outbox(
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
  rc = cfc_room_orm_acc_destroy(
      orm_db->vtable->bind_string(q, 1, sync->dao->meta->name), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  for (;;) {
    has_row = 0;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->step(q, &has_row), CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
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
        goto cleanup;
      }
      items = (cfc_room_outbox_work_item_t *)arr_raw;
      cap = new_cap;
    }

    memset(&items[count], 0, sizeof(items[count]));
    pk_col = NULL;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 0, &pk_col),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    st_i32 = 0;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_int32(q, 1, &st_i32),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    ts_i64 = (int64_t)0;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_int64(q, 2, &ts_i64),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    etag_col = NULL;
    is_null_flag = 1;
    rc = cfc_room_orm_acc_destroy(orm_db->vtable->is_null(q, 3, &is_null_flag),
                                  CFC_OK);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (is_null_flag == 0) {
      rc = cfc_room_orm_acc_destroy(orm_db->vtable->get_string(q, 3, &etag_col),
                                    CFC_OK);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }

    rc = cfc_strdup(sync->alloc, pk_col, &items[count].pk_text);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    items[count].sync_state = (cfc_room_sync_state_e)st_i32;
    items[count].local_updated_at = ts_i64;
    count += 1u;

    rc = cfc_room_sync_opt_strdup(sync->alloc, etag_col,
                                  &items[count - 1u].base_etag);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  rc = cfc_room_stmt_fin_destroy(orm_db, q, CFC_OK);
  q = NULL;
  if (rc != CFC_OK) {
    goto cleanup;
  }
  *out_items = items;
  *out_count = count;
  return CFC_OK;

cleanup:
  if (q != NULL) {
    rc = cfc_room_stmt_fin_destroy(orm_db, q, rc);
  }
  return cfc_room_work_items_destroy(sync->alloc, &items, count, rc);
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
