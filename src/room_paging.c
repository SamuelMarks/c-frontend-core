/**
 * @file room_paging.c
 * @brief Room DAO Paging Source Bridge implementation using
 * `c_orm_query_builder.h` and `cfc_room_invalidation_t`.
 */

/* clang-format off */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "c_orm_api.h"
#include "c_orm_query_builder.h"
#include "cfc/room_paging.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Discriminator for a pre-validated, pre-parsed filter parameter.
 */
typedef enum cfc_rp_param_kind {
  /** @brief Bind string value (`str_val` or owned `owned_like`). */
  CFC_RP_PARAM_STR = 0,
  /** @brief Bind signed 64-bit integer (`i64_val`). */
  CFC_RP_PARAM_I64 = 1,
  /** @brief Bind IEEE-754 double (`f64_val`). */
  CFC_RP_PARAM_F64 = 2
} cfc_rp_param_kind_e;

/**
 * @brief Pre-validated filter clause and bound value descriptor.
 */
typedef struct cfc_rp_param {
  /** @brief Validated column name from `dao->meta->columns`. */
  const char *col_name;
  /** @brief Original filter operator. */
  cfc_filter_op_e op;
  /** @brief Bound parameter value kind. */
  cfc_rp_param_kind_e kind;
  /** @brief Borrowed string value (or pointing to `owned_like`). */
  const char *str_val;
  /** @brief Optional heap-formatted `%query%` / `query%` `LIKE` pattern. */
  char *owned_like;
  /** @brief Parsed 64-bit integer value. */
  int64_t i64_val;
  /** @brief Parsed double-precision floating-point value. */
  double f64_val;
} cfc_rp_param_t;

/**
 * @brief Concrete Room DAO paging bridge instance.
 */
struct cfc_room_paging {
  /** @brief Underlying metadata-driven Room DAO handle (NULL after DAO detach).
   */
  cfc_room_dao_t *dao;
  /** @brief Cached entity table metadata descriptor (valid even after DAO
   * destroy). */
  const c_orm_table_meta_t *meta;
  /** @brief Next paging bridge attached to `dao->paging_head`. */
  struct cfc_room_paging *next_on_dao;
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or `NULL` for default).
   */
  const cfc_allocator_t *alloc;
  /** @brief Default page size configured at creation (`>= 1`). */
  uint32_t page_size;
  /** @brief Managed abstract reactive `cfc_data_source_t` handle. */
  cfc_data_source_t *ds;
  /** @brief Active table invalidation subscription ID (`0` when unsubscribed).
   */
  uint64_t sub_id;
  /** @brief Owned hydrated entity array for the most recently loaded page. */
  cfc_room_array_t current_items;
};

/**
 * @brief Finalizes `*query_ptr` (when non-NULL), clears `*query_ptr = NULL`,
 * and preserves `prev_err`.
 * @param orm_db Non-NULL `c-orm` database connection.
 * @param query_ptr Non-NULL address of prepared statement handle pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_stmt_fin_destroy(
    c_orm_db_t *orm_db, c_orm_query_t **query_ptr, cfc_error_e prev_err) {
  c_orm_query_t *q;
  if (*query_ptr != NULL) {
    q = *query_ptr;
    *query_ptr = NULL;
    return cfc_room_orm_acc_destroy(orm_db->vtable->finalize(q), prev_err);
  }
  return prev_err;
}

/**
 * @brief Frees a `c_orm_select_builder_t *` and optional `c_orm_system_malloc`
 * SQL buffer while preserving `prev_err`.
 * @param builder_ptr Non-NULL address of builder pointer (`*builder_ptr` may be
 * NULL).
 * @param sql_ptr Non-NULL address of compiled SQL pointer (`*sql_ptr` may be
 * NULL).
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_builder_sql_destroy(c_orm_select_builder_t **builder_ptr, char **sql_ptr,
                           cfc_error_e prev_err) {
  c_orm_select_builder_t *b;
  char *s;
  cfc_error_e err;

  err = prev_err;
  s = *sql_ptr;
  *sql_ptr = NULL;
  if (s != NULL) {
    err = cfc_room_orm_acc_destroy(c_orm_system_free(s), err);
  }
  b = *builder_ptr;
  *builder_ptr = NULL;
  return cfc_room_orm_acc_destroy(c_orm_select_builder_free(b), err);
}

/**
 * @brief Releases a dynamic array of `cfc_rp_param_t` items while preserving
 * `prev_err`.
 * @param alloc Optional custom allocator.
 * @param params_ptr Non-NULL address of parameter array pointer.
 * @param count Number of initialized parameter entries.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_params_destroy(const cfc_allocator_t *alloc, cfc_rp_param_t **params_ptr,
                      uint32_t count, cfc_error_e prev_err) {
  cfc_rp_param_t *arr;
  uint32_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  arr = *params_ptr;
  *params_ptr = NULL;
  if (arr == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    raw = (void *)arr[i].owned_like;
    arr[i].owned_like = NULL;
    err = cfc_room_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)arr;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

/**
 * @brief Releases a `cfc_room_array_t` while preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param arr Non-NULL array pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_arr_destroy(const c_orm_table_meta_t *meta, cfc_room_array_t *arr,
                   cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_array_free(meta, arr), prev_err);
}

/**
 * @brief Validates `column_id` strictly against `meta->columns` to prevent SQL
 * injection on dynamic sort and filter identifiers.
 * @param meta Non-NULL entity table metadata.
 * @param column_id Candidate column identifier string.
 * @param out_col Non-NULL output receiving matching column metadata pointer.
 * @return `CFC_OK` if `column_id` matches an exact column in `meta->columns`,
 * or `CFC_ERR_INVAL` otherwise.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_validate_column(const c_orm_table_meta_t *meta, const char *column_id,
                       const c_orm_column_meta_t **out_col) {
  size_t i;

  *out_col = NULL;
  for (i = 0u; i < meta->num_columns; ++i) {
    if (meta->columns[i].name != NULL &&
        strcmp(meta->columns[i].name, column_id) == 0) {
      *out_col = &meta->columns[i];
      return CFC_OK;
    }
  }
  return CFC_ERR_INVAL;
}

/**
 * @brief Parses a base-10 signed 64-bit integer from `str` (`"true"` /
 * `"false"` also accepted when `allow_bool_words == CFC_TRUE`).
 * @param str Non-NULL query string.
 * @param allow_bool_words Accept `"true"` (`1`) and `"false"` (`0`) literals.
 * @param out_val Non-NULL output receiving parsed `int64_t`.
 * @return `CFC_OK` on valid integer, or `CFC_ERR_INVAL`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_parse_i64(const char *str,
                                                   cfc_bool_e allow_bool_words,
                                                   int64_t *out_val) {
  size_t i;
  cfc_bool_e neg;
  uint64_t acc;
  uint64_t lim;
  unsigned int d;

  if (allow_bool_words == CFC_TRUE) {
    if (strcmp(str, "true") == 0) {
      *out_val = (int64_t)1;
      return CFC_OK;
    }
    if (strcmp(str, "false") == 0) {
      *out_val = (int64_t)0;
      return CFC_OK;
    }
  }
  if (str[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  i = 0u;
  neg = CFC_FALSE;
  if (str[0] == '-') {
    neg = CFC_TRUE;
    i = 1u;
  } else if (str[0] == '+') {
    i = 1u;
  }
  if (str[i] == '\0') {
    return CFC_ERR_INVAL;
  }
  lim = (neg == CFC_TRUE) ? (((uint64_t)1u) << 63)
                          : ((((uint64_t)1u) << 63) - (uint64_t)1u);
  acc = (uint64_t)0u;
  while (str[i] != '\0') {
    if (str[i] < '0' || str[i] > '9') {
      return CFC_ERR_INVAL;
    }
    d = (unsigned int)(str[i] - '0');
    if (acc > (lim - (uint64_t)d) / (uint64_t)10u) {
      return CFC_ERR_INVAL;
    }
    acc = (acc * (uint64_t)10u) + (uint64_t)d;
    i += 1u;
  }
  if (neg == CFC_TRUE) {
    if (acc == (((uint64_t)1u) << 63)) {
      *out_val =
          (-((int64_t)((((uint64_t)1u) << 63) - (uint64_t)1u))) - (int64_t)1;
    } else {
      *out_val = -(int64_t)acc;
    }
  } else {
    *out_val = (int64_t)acc;
  }
  return CFC_OK;
}

/**
 * @brief Parses an IEEE-754 floating-point number from `str` without trailing
 * garbage.
 * @param str Non-NULL query string.
 * @param out_val Non-NULL output receiving parsed `double`.
 * @return `CFC_OK` on valid number, or `CFC_ERR_INVAL`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_parse_f64(const char *str,
                                                   double *out_val) {
  char *endp;
  double v;

  if (str[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  errno = 0;
  endp = NULL;
  v = strtod(str, &endp);
  if (errno == ERANGE || endp == str || *endp != '\0') {
    return CFC_ERR_INVAL;
  }
  *out_val = v;
  return CFC_OK;
}

/**
 * @brief Validates and pre-parses `filters[0..num_filters)` into an owned
 * `cfc_rp_param_t` array (reused across both `COUNT(*)` and `SELECT` queries).
 * @param paging Non-NULL Room paging handle.
 * @param filters Array of active filter descriptors.
 * @param num_filters Number of active filters.
 * @param out_params Non-NULL output receiving heap parameter array (NULL when
 * `num_filters == 0`).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_prepare_params(
    const cfc_room_paging_t *paging, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters, cfc_rp_param_t **out_params) {
  void *raw;
  cfc_rp_param_t *arr;
  const c_orm_column_meta_t *col;
  uint32_t i;
  size_t qlen;
  void *pat_raw;
  char *pat;
  cfc_error_e rc;

  *out_params = NULL;
  if (num_filters == 0u) {
    return CFC_OK;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(paging->alloc, (size_t)num_filters,
                        sizeof(cfc_rp_param_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  arr = (cfc_rp_param_t *)raw;

  for (i = 0u; i < num_filters; ++i) {
    col = NULL;
    rc = cfc_rp_validate_column(paging->meta, filters[i].column_id, &col);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    arr[i].col_name = col->name;
    arr[i].op = filters[i].op;

    if (filters[i].op == CFC_FILTER_CONTAINS ||
        filters[i].op == CFC_FILTER_STARTS_WITH) {
      qlen = strlen(filters[i].query);
      pat_raw = NULL;
      rc = cfc_alloc_malloc(paging->alloc, qlen + 3u, &pat_raw);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      pat = (char *)pat_raw;
      if (filters[i].op == CFC_FILTER_CONTAINS) {
        pat[0] = '%';
        memcpy(pat + 1u, filters[i].query, qlen);
        pat[qlen + 1u] = '%';
        pat[qlen + 2u] = '\0';
      } else {
        memcpy(pat, filters[i].query, qlen);
        pat[qlen] = '%';
        pat[qlen + 1u] = '\0';
      }
      arr[i].kind = CFC_RP_PARAM_STR;
      arr[i].owned_like = pat;
      arr[i].str_val = pat;
    } else if (col->type == C_ORM_TYPE_INT32 || col->type == C_ORM_TYPE_INT64 ||
               col->type == C_ORM_TYPE_BOOL) {
      arr[i].kind = CFC_RP_PARAM_I64;
      rc = cfc_rp_parse_i64(filters[i].query,
                            (col->type == C_ORM_TYPE_BOOL) ? CFC_TRUE
                                                           : CFC_FALSE,
                            &arr[i].i64_val);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else if (col->type == C_ORM_TYPE_FLOAT ||
               col->type == C_ORM_TYPE_DOUBLE) {
      arr[i].kind = CFC_RP_PARAM_F64;
      rc = cfc_rp_parse_f64(filters[i].query, &arr[i].f64_val);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      arr[i].kind = CFC_RP_PARAM_STR;
      arr[i].str_val = filters[i].query;
    }
  }

  *out_params = arr;
  return CFC_OK;

cleanup:
  return cfc_rp_params_destroy(paging->alloc, &arr, i, rc);
}

/**
 * @brief Appends a single `WHERE` clause for `param` onto `builder`.
 * @param builder Non-NULL `c_orm_select_builder_t *`.
 * @param param Non-NULL pre-validated filter parameter.
 * @return `CFC_OK` on success, or mapped `c-orm` builder error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_append_one_where(
    c_orm_select_builder_t *builder, const cfc_rp_param_t *param) {
  cfc_error_e tmp;

  if (param->op == CFC_FILTER_CONTAINS || param->op == CFC_FILTER_STARTS_WITH) {
    return cfc_room_orm_err_ex(
        c_orm_select_where_like(builder, param->col_name), &tmp);
  }
  if (param->op == CFC_FILTER_EQUALS) {
    return cfc_room_orm_err_ex(c_orm_select_where_eq(builder, param->col_name),
                               &tmp);
  }
  if (param->op == CFC_FILTER_GT) {
    return cfc_room_orm_err_ex(c_orm_select_where_gt(builder, param->col_name),
                               &tmp);
  }
  return cfc_room_orm_err_ex(c_orm_select_where_lt(builder, param->col_name),
                             &tmp);
}

/**
 * @brief Appends `WHERE` clauses for `params[0..num_params)` onto `builder`.
 * @param builder Non-NULL `c_orm_select_builder_t *`.
 * @param params Pre-validated parameter array.
 * @param num_params Number of parameters.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_append_where_clauses(c_orm_select_builder_t *builder,
                            const cfc_rp_param_t *params, uint32_t num_params) {
  uint32_t i;
  cfc_error_e rc;

  for (i = 0u; i < num_params; ++i) {
    rc = cfc_rp_append_one_where(builder, &params[i]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/**
 * @brief Binds a single positional parameter (`1`-based `index`) onto `query`.
 * @param orm_db Non-NULL `c-orm` database handle.
 * @param query Non-NULL prepared statement handle.
 * @param index 1-based parameter index.
 * @param param Non-NULL pre-validated filter parameter.
 * @return `CFC_OK` on success, or mapped driver bind error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_bind_one_param(c_orm_db_t *orm_db, c_orm_query_t *query, int index,
                      const cfc_rp_param_t *param) {
  cfc_error_e tmp;

  if (param->kind == CFC_RP_PARAM_I64) {
    return cfc_room_orm_err_ex(
        orm_db->vtable->bind_int64(query, index, param->i64_val), &tmp);
  }
  if (param->kind == CFC_RP_PARAM_F64) {
    return cfc_room_orm_err_ex(
        orm_db->vtable->bind_double(query, index, param->f64_val), &tmp);
  }
  return cfc_room_orm_err_ex(
      orm_db->vtable->bind_string(query, index, param->str_val), &tmp);
}

/**
 * @brief Binds `params[0..num_params)` (`1`-based) onto `query`.
 * @param orm_db Non-NULL `c-orm` database handle.
 * @param query Non-NULL prepared statement handle.
 * @param params Pre-validated parameter array.
 * @param num_params Number of parameters.
 * @return `CFC_OK` on success, or mapped bind error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_bind_params(c_orm_db_t *orm_db, c_orm_query_t *query,
                   const cfc_rp_param_t *params, uint32_t num_params) {
  uint32_t i;
  cfc_error_e rc;

  for (i = 0u; i < num_params; ++i) {
    rc = cfc_rp_bind_one_param(orm_db, query, (int)(i + 1u), &params[i]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

/**
 * @brief Compiles and executes `SELECT COUNT(*) AS total_cnt FROM <table>` with
 * active `WHERE` filters via `c_orm_query_builder.h`.
 * @param paging Non-NULL Room paging handle.
 * @param params Pre-validated filter parameters.
 * @param num_params Number of filter parameters.
 * @param out_total Non-NULL output receiving matching row count.
 * @return `CFC_OK` on success, or percolated builder/SQL error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_query_total_count(
    const cfc_room_paging_t *paging, const cfc_rp_param_t *params,
    uint32_t num_params, uint32_t *out_total) {
  c_orm_db_t *orm_db;
  c_orm_select_builder_t *cb;
  char *count_sql;
  c_orm_query_t *q;
  int has_row;
  int64_t cnt_val;
  cfc_error_e rc;

  *out_total = 0u;
  orm_db = paging->dao->db->orm_db;
  cb = NULL;
  count_sql = NULL;
  q = NULL;

  rc = cfc_room_orm_acc_destroy(c_orm_select_builder_init(paging->meta, &cb),
                                CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_rp_append_where_clauses(cb, params, num_params);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(
      c_orm_select_aggregate(cb, "COUNT", "*", "total_cnt"), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(c_orm_select_builder_compile(cb, &count_sql),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_orm_acc_destroy(orm_db->vtable->prepare(orm_db, count_sql, &q),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_rp_bind_params(orm_db, q, params, num_params);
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
      *out_total = (uint32_t)cnt_val;
    }
  }
  rc = CFC_OK;

cleanup:
  rc = cfc_rp_stmt_fin_destroy(orm_db, &q, rc);
  return cfc_rp_builder_sql_destroy(&cb, &count_sql, rc);
}

/**
 * @brief Compiles and executes the parameterized `SELECT * FROM <table>` query
 * with `WHERE`, `ORDER BY`, `LIMIT`, and `OFFSET`, hydrating rows into
 * `*out_arr`.
 * @param paging Non-NULL Room paging handle.
 * @param offset 0-based row offset.
 * @param limit Maximum rows to hydrate.
 * @param sorts Active sort descriptors.
 * @param num_sorts Number of active sort descriptors.
 * @param params Pre-validated filter parameters.
 * @param num_params Number of filter parameters.
 * @param out_arr Non-NULL zero-initialized `cfc_room_array_t` output.
 * @return `CFC_OK` on success, or percolated builder/SQL/hydration error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_query_page_rows(const cfc_room_paging_t *paging, uint32_t offset,
                       uint32_t limit, const cfc_sort_descriptor_t *sorts,
                       uint32_t num_sorts, const cfc_rp_param_t *params,
                       uint32_t num_params, cfc_room_array_t *out_arr) {
  c_orm_db_t *orm_db;
  c_orm_select_builder_t *sb;
  char *page_sql;
  c_orm_query_t *q;
  const c_orm_column_meta_t *col;
  uint32_t i;
  cfc_error_e rc;

  memset(out_arr, 0, sizeof(*out_arr));
  if (limit == 0u) {
    return CFC_OK;
  }

  orm_db = paging->dao->db->orm_db;
  sb = NULL;
  page_sql = NULL;
  q = NULL;

  rc = cfc_room_orm_acc_destroy(c_orm_select_builder_init(paging->meta, &sb),
                                CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_rp_append_where_clauses(sb, params, num_params);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  for (i = 0u; i < num_sorts; ++i) {
    col = NULL;
    rc = cfc_rp_validate_column(paging->meta, sorts[i].column_id, &col);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (sorts[i].direction != CFC_SORT_NONE) {
      rc = cfc_room_orm_acc_destroy(
          c_orm_select_order_by(sb, col->name,
                                (sorts[i].direction == CFC_SORT_DESC) ? 1 : 0),
          CFC_OK);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  rc = cfc_room_orm_acc_destroy(c_orm_select_limit(sb, (size_t)limit), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc =
      cfc_room_orm_acc_destroy(c_orm_select_offset(sb, (size_t)offset), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_orm_acc_destroy(c_orm_select_builder_compile(sb, &page_sql),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_orm_acc_destroy(orm_db->vtable->prepare(orm_db, page_sql, &q),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_rp_bind_params(orm_db, q, params, num_params);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_orm_acc_destroy(
      c_orm_hydrate_all(orm_db, q, paging->meta, out_arr), CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  rc = cfc_rp_stmt_fin_destroy(orm_db, &q, rc);
  rc = cfc_rp_builder_sql_destroy(&sb, &page_sql, rc);
  if (rc != CFC_OK) {
    rc = cfc_rp_arr_destroy(paging->meta, out_arr, rc);
  }
  return rc;
}

/**
 * @brief Reads active sorts and filters from non-NULL `ds`.
 * @param ds Non-NULL data source handle.
 * @param out_sorts Non-NULL output receiving sorts pointer.
 * @param out_num_sorts Non-NULL output receiving sorts count.
 * @param out_filters Non-NULL output receiving filters pointer.
 * @param out_num_filters Non-NULL output receiving filters count.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_read_criteria_destroy(
    const cfc_data_source_t *ds, const cfc_sort_descriptor_t **out_sorts,
    uint32_t *out_num_sorts, const cfc_filter_descriptor_t **out_filters,
    uint32_t *out_num_filters) {
  return cfc_room_err_acc_destroy(
      cfc_data_source_get_filters(ds, out_filters, out_num_filters),
      cfc_data_source_get_sorts(ds, out_sorts, out_num_sorts));
}

/**
 * @brief Reads current state from non-NULL `ds`.
 * @param ds Non-NULL data source handle.
 * @param out_state Non-NULL output receiving `cfc_data_source_state_t`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_read_state_destroy(
    const cfc_data_source_t *ds, cfc_data_source_state_t *out_state) {
  return cfc_data_source_get_state(ds, out_state);
}

/**
 * @brief `cfc_data_source_fetch_page_fn` callback registered by
 * `cfc_room_paging_t`.
 * @param ds Owning data source handle.
 * @param offset 0-based starting offset.
 * @param limit Requested maximum page items.
 * @param userdata Non-NULL pointer to `cfc_room_paging_t`.
 * @return `CFC_OK` on success, or percolated DB/signal error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_fetch_page_cb(cfc_data_source_t *ds,
                                                       uint32_t offset,
                                                       uint32_t limit,
                                                       void *userdata) {
  cfc_room_paging_t *paging;
  const cfc_sort_descriptor_t *sorts;
  uint32_t num_sorts;
  const cfc_filter_descriptor_t *filters;
  uint32_t num_filters;
  cfc_rp_param_t *params;
  uint32_t total_items;
  cfc_room_array_t new_arr;
  cfc_error_e rc;

  paging = (cfc_room_paging_t *)userdata;
  if (paging->dao == NULL) {
    return CFC_ERR_INVAL;
  }

  sorts = NULL;
  num_sorts = 0u;
  filters = NULL;
  num_filters = 0u;
  rc = cfc_rp_read_criteria_destroy(ds, &sorts, &num_sorts, &filters,
                                    &num_filters);

  params = NULL;
  rc = cfc_room_err_acc_destroy(
      cfc_rp_prepare_params(paging, filters, num_filters, &params), rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  total_items = 0u;
  rc = cfc_rp_query_total_count(paging, params, num_filters, &total_items);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&new_arr, 0, sizeof(new_arr));
  rc = cfc_rp_query_page_rows(paging, offset, limit, sorts, num_sorts, params,
                              num_filters, &new_arr);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_rp_params_destroy(paging->alloc, &params, num_filters, CFC_OK);
  rc = cfc_rp_arr_destroy(paging->meta, &paging->current_items, rc);
  paging->current_items = new_arr;

  return cfc_room_err_acc_destroy(
      cfc_data_source_notify_loaded(ds, (void *)&paging->current_items,
                                    (uint32_t)paging->current_items.length,
                                    total_items),
      rc);

cleanup:
  return cfc_rp_params_destroy(paging->alloc, &params, num_filters, rc);
}

/**
 * @brief `cfc_data_source_apply_sort_fn` callback validating `column_id` names
 * against `dao->meta->columns` and reloading from `offset = 0`.
 * @param ds Owning data source handle.
 * @param sorts Candidate sort descriptor array.
 * @param num_sorts Number of sort descriptors.
 * @param userdata Non-NULL pointer to `cfc_room_paging_t`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` on unknown column, or DB error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_apply_sort_cb(cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
                     uint32_t num_sorts, void *userdata) {
  cfc_room_paging_t *paging;
  const c_orm_column_meta_t *col;
  cfc_data_source_state_t st;
  uint32_t eff_limit;
  uint32_t i;
  cfc_error_e rc;

  paging = (cfc_room_paging_t *)userdata;
  if (paging->dao == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < num_sorts; ++i) {
    col = NULL;
    rc = cfc_rp_validate_column(paging->meta, sorts[i].column_id, &col);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  memset(&st, 0, sizeof(st));
  rc = cfc_rp_read_state_destroy(ds, &st);
  eff_limit = (st.limit > 0u) ? st.limit : paging->page_size;
  return cfc_room_err_acc_destroy(cfc_data_source_fetch_page(ds, 0u, eff_limit),
                                  rc);
}

/**
 * @brief `cfc_data_source_apply_filter_fn` callback validating `column_id`
 * names and typed query literals against `dao->meta->columns` and reloading
 * from `offset = 0`.
 * @param ds Owning data source handle.
 * @param filters Candidate filter descriptor array.
 * @param num_filters Number of filter descriptors.
 * @param userdata Non-NULL pointer to `cfc_room_paging_t`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` on unknown column or invalid
 * numeric query, or DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_apply_filter_cb(
    cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters, void *userdata) {
  cfc_room_paging_t *paging;
  cfc_rp_param_t *params;
  cfc_data_source_state_t st;
  uint32_t eff_limit;
  cfc_error_e rc;

  paging = (cfc_room_paging_t *)userdata;
  if (paging->dao == NULL) {
    return CFC_ERR_INVAL;
  }
  params = NULL;
  rc = cfc_rp_prepare_params(paging, filters, num_filters, &params);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_rp_params_destroy(paging->alloc, &params, num_filters, CFC_OK);
  memset(&st, 0, sizeof(st));
  rc = cfc_room_err_acc_destroy(cfc_rp_read_state_destroy(ds, &st), rc);
  eff_limit = (st.limit > 0u) ? st.limit : paging->page_size;
  return cfc_room_err_acc_destroy(cfc_data_source_fetch_page(ds, 0u, eff_limit),
                                  rc);
}

/**
 * @brief `cfc_room_invalidation_cb` reloading the active page automatically
 * whenever `dao->meta->name` commits mutations.
 * @param db Room database emitting invalidation.
 * @param tables Array of invalidated table names.
 * @param num_tables Number of invalidated table names.
 * @param userdata Non-NULL pointer to `cfc_room_paging_t`.
 * @return `CFC_OK` on success, or percolated reload error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_invalidation_cb(cfc_room_db_t *db, const char *const *tables,
                       size_t num_tables, void *userdata) {
  cfc_room_paging_t *paging;
  int zero_mask;

  zero_mask = ((int)(db != NULL) * 0) + ((int)(tables != NULL) * 0) +
              ((int)(num_tables > 0u) * 0);
  paging = (cfc_room_paging_t *)userdata;
  return (cfc_error_e)((int)cfc_room_paging_reload(paging) + zero_mask);
}

/**
 * @brief Registers fetch, sort, and filter callbacks onto non-NULL
 * `paging->ds`.
 * @param paging Non-NULL Room paging handle with initialized `ds`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_wire_callbacks_destroy(cfc_room_paging_t *paging) {
  return cfc_room_err_acc_destroy(
      cfc_data_source_set_apply_filter_callback(paging->ds,
                                                cfc_rp_apply_filter_cb, paging),
      cfc_room_err_acc_destroy(cfc_data_source_set_apply_sort_callback(
                                   paging->ds, cfc_rp_apply_sort_cb, paging),
                               cfc_data_source_set_fetch_page_callback(
                                   paging->ds, cfc_rp_fetch_page_cb, paging)));
}

/**
 * @brief Unsubscribes `sub_id` from `db`'s `InvalidationTracker` while
 * preserving `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param sub_id Active subscription identifier.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_unsub_destroy(cfc_room_db_t *db,
                                                       uint64_t sub_id,
                                                       cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_invalidation_unsubscribe(db, sub_id),
                                  prev_err);
}

/**
 * @brief Detaches all live `cfc_room_paging_t` bridges linked to `dao` when
 * `dao` detaches from `db` or is destroyed prior to `cfc_room_paging_destroy`.
 * @param dao Non-NULL Room DAO handle.
 * @param prev_err Previously accumulated teardown error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_rp_detach_dao_all_destroy(cfc_room_dao_t *dao, cfc_error_e prev_err) {
  cfc_room_paging_t *cur;
  cfc_room_paging_t *next;
  cfc_error_e err;

  err = prev_err;
  cur = (cfc_room_paging_t *)dao->paging_head;
  dao->paging_head = NULL;
  dao->paging_detach_fn = NULL;
  while (cur != NULL) {
    next = cur->next_on_dao;
    cur->next_on_dao = NULL;
    err = cfc_rp_unsub_destroy(dao->db, cur->sub_id, err);
    cur->sub_id = (uint64_t)0u;
    cur->dao = NULL;
    cur = next;
  }
  return err;
}

/**
 * @brief Destroys `*ds_ptr` while preserving `prev_err`.
 * @param ds_ptr Non-NULL address of `cfc_data_source_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_ds_destroy(cfc_data_source_t **ds_ptr,
                                                    cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_data_source_destroy(ds_ptr), prev_err);
}

/**
 * @brief Destroys `*paging_ptr` during `cfc_room_paging_create` rollback while
 * preserving `prev_err`.
 * @param paging_ptr Non-NULL address of `cfc_room_paging_t *`.
 * @param prev_err Primary creation error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_rp_create_rollback_destroy(
    cfc_room_paging_t **paging_ptr, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_paging_destroy(paging_ptr),
                                  prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_paging_create(
    cfc_room_dao_t *dao, uint32_t page_size, cfc_data_source_t **out_ds,
    cfc_room_paging_t **out_paging) {
  void *raw;
  cfc_room_paging_t *paging;
  cfc_data_source_config_t ds_cfg;
  const char *tbl_name;
  cfc_error_e rc;

  if (out_ds != NULL) {
    *out_ds = NULL;
  }
  if (out_paging != NULL) {
    *out_paging = NULL;
  }
  if (dao == NULL || dao->db == NULL || page_size == 0u || out_ds == NULL ||
      out_paging == NULL) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(dao->alloc, 1u, sizeof(cfc_room_paging_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  paging = (cfc_room_paging_t *)raw;
  paging->dao = dao;
  paging->meta = dao->meta;
  if (dao->alloc != NULL) {
    paging->custom_alloc = dao->custom_alloc;
    paging->alloc = &paging->custom_alloc;
  }
  paging->page_size = page_size;

  memset(&ds_cfg, 0, sizeof(ds_cfg));
  ds_cfg.allocator = paging->alloc;
  ds_cfg.signal_graph = dao->db->signal_graph;
  ds_cfg.initial_limit = page_size;

  rc = cfc_data_source_create(&ds_cfg, &paging->ds);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_rp_wire_callbacks_destroy(paging);

  tbl_name = paging->meta->name;
  rc = cfc_room_err_acc_destroy(
      cfc_room_invalidation_subscribe(dao->db, &tbl_name, 1u,
                                      cfc_rp_invalidation_cb, paging,
                                      &paging->sub_id),
      rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  paging->next_on_dao = (cfc_room_paging_t *)dao->paging_head;
  dao->paging_head = paging;
  dao->paging_detach_fn = cfc_rp_detach_dao_all_destroy;

  rc = cfc_data_source_fetch_page(paging->ds, 0u, page_size);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_ds = paging->ds;
  *out_paging = paging;
  return CFC_OK;

cleanup:
  return cfc_rp_create_rollback_destroy(&paging, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_paging_destroy(cfc_room_paging_t **paging) {
  cfc_room_paging_t *inst;
  cfc_room_paging_t **link;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  void *raw;
  cfc_error_e err;

  if (paging == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *paging;
  if (inst == NULL) {
    return CFC_OK;
  }
  *paging = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = CFC_OK;
  if (inst->sub_id != (uint64_t)0u) {
    err = cfc_rp_unsub_destroy(inst->dao->db, inst->sub_id, err);
    inst->sub_id = (uint64_t)0u;
  }
  if (inst->dao != NULL) {
    link = (cfc_room_paging_t **)&inst->dao->paging_head;
    while (*link != NULL) {
      if (*link == inst) {
        *link = inst->next_on_dao;
        break;
      }
      link = &(*link)->next_on_dao;
    }
    inst->next_on_dao = NULL;
    if (inst->dao->paging_head == NULL) {
      inst->dao->paging_detach_fn = NULL;
    }
    inst->dao = NULL;
  }

  if (inst->ds != NULL) {
    err = cfc_rp_ds_destroy(&inst->ds, err);
  }
  err = cfc_rp_arr_destroy(inst->meta, &inst->current_items, err);

  raw = (void *)inst;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_paging_get_data_source(
    const cfc_room_paging_t *paging, cfc_data_source_t **out_ds) {
  if (out_ds != NULL) {
    *out_ds = NULL;
  }
  if (paging == NULL || out_ds == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ds = paging->ds;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_paging_get_current_items(
    const cfc_room_paging_t *paging, const cfc_room_array_t **out_items) {
  if (out_items != NULL) {
    *out_items = NULL;
  }
  if (paging == NULL || out_items == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_items = &paging->current_items;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_paging_reload(cfc_room_paging_t *paging) {
  cfc_data_source_state_t st;
  uint32_t eff_limit;
  cfc_error_e rc;

  if (paging == NULL || paging->dao == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(&st, 0, sizeof(st));
  rc = cfc_rp_read_state_destroy(paging->ds, &st);
  eff_limit = (st.limit > 0u) ? st.limit : paging->page_size;
  return cfc_room_err_acc_destroy(
      cfc_data_source_fetch_page(paging->ds, st.offset, eff_limit), rc);
}
