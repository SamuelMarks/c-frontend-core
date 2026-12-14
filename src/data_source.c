/**
 * @file data_source.c
 * @brief Implementation of paginated, sorted, and filtered reactive
 * `cfc_data_source_t`.
 */

/* clang-format off */
#include <string.h>
#include "cfc/data_source.h"
#include "cfc/string_safe.h"
#ifndef CFC_NO_SIGNALS
#include "signals_internal.h"
#endif
/* clang-format on */

/**
 * @brief Concrete reactive data source instance.
 */
struct cfc_data_source {
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or `NULL` for default).
   */
  const cfc_allocator_t *alloc;
  /** @brief Current pagination, loading, and error telemetry snapshot. */
  cfc_data_source_state_t state;
  /** @brief Owned deep-copied array of active sort descriptors. */
  cfc_sort_descriptor_t *sorts;
  /** @brief Number of active sort descriptors in `sorts`. */
  uint32_t num_sorts;
  /** @brief Owned deep-copied array of active filter descriptors. */
  cfc_filter_descriptor_t *filters;
  /** @brief Number of active filter descriptors in `filters`. */
  uint32_t num_filters;
  /** @brief Registered page-fetch callback. */
  cfc_data_source_fetch_page_fn fetch_page_fn;
  /** @brief Opaque user context forwarded to `fetch_page_fn`. */
  void *fetch_page_userdata;
  /** @brief Registered sort-application callback. */
  cfc_data_source_apply_sort_fn apply_sort_fn;
  /** @brief Opaque user context forwarded to `apply_sort_fn`. */
  void *apply_sort_userdata;
  /** @brief Registered filter-application callback. */
  cfc_data_source_apply_filter_fn apply_filter_fn;
  /** @brief Opaque user context forwarded to `apply_filter_fn`. */
  void *apply_filter_userdata;
  /** @brief Generation counter incremented on each tentative sort swap. */
  uint32_t sort_gen;
  /** @brief Generation counter incremented on each tentative filter swap. */
  uint32_t filter_gen;
  /** @brief Tracks whether an error state was already emitted inside
   * `fetch_page`. */
  cfc_bool_e emitted_err_in_fetch;
  /** @brief Optional custom page payload destructor callback. */
  cfc_destructor_fn data_destructor_fn;
#ifdef CFC_NO_SIGNALS
  /** @brief Active retained `page_data` pointer in signal-free builds. */
  void *current_data;
#else
  /** @brief Owned `CFC_SIGNAL_TYPE_POINTER` signal emitting `&ds->state`. */
  cfc_signal_t *state_signal;
  /** @brief Owned `CFC_SIGNAL_TYPE_POINTER` signal emitting `page_data`. */
  cfc_signal_t *data_signal;
  /** @brief Optional externally bound `CFC_SIGNAL_TYPE_POINTER` state signal.
   */
  cfc_signal_t *bound_state_signal;
  /** @brief Optional externally bound `CFC_SIGNAL_TYPE_POINTER` data signal. */
  cfc_signal_t *bound_data_signal;
#endif
};

/**
 * @brief Preserves earliest error across sequential cleanup operations.
 * @param next_err Error returned by latest cleanup call.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, else `next_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_err_acc_destroy(cfc_error_e next_err,
                                                         cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

/**
 * @brief Frees `*ptr` via `alloc`, zeroes `*ptr`, and preserves `prev_err`.
 * @param alloc Optional custom allocator.
 * @param ptr Non-NULL address of heap pointer to release.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  void *raw;

  raw = *ptr;
  *ptr = NULL;
  if (raw == NULL) {
    return prev_err;
  }
  return cfc_ds_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Releases a deep-copied array of sort descriptors and preserves
 * `prev_err`.
 * @param alloc Optional custom allocator.
 * @param sorts_ptr Non-NULL address of sort descriptor array pointer.
 * @param count Number of initialized entries in `*sorts_ptr`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_sorts_destroy(
    const cfc_allocator_t *alloc, cfc_sort_descriptor_t **sorts_ptr,
    uint32_t count, cfc_error_e prev_err) {
  cfc_sort_descriptor_t *arr;
  uint32_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  arr = *sorts_ptr;
  *sorts_ptr = NULL;
  if (arr == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    raw = (void *)(size_t)arr[i].column_id;
    arr[i].column_id = NULL;
    err = cfc_ds_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)arr;
  return cfc_ds_free_acc_destroy(alloc, &raw, err);
}

/**
 * @brief Releases a deep-copied array of filter descriptors and preserves
 * `prev_err`.
 * @param alloc Optional custom allocator.
 * @param filters_ptr Non-NULL address of filter descriptor array pointer.
 * @param count Number of initialized entries in `*filters_ptr`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_filters_destroy(
    const cfc_allocator_t *alloc, cfc_filter_descriptor_t **filters_ptr,
    uint32_t count, cfc_error_e prev_err) {
  cfc_filter_descriptor_t *arr;
  uint32_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  arr = *filters_ptr;
  *filters_ptr = NULL;
  if (arr == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    raw = (void *)(size_t)arr[i].column_id;
    arr[i].column_id = NULL;
    err = cfc_ds_free_acc_destroy(alloc, &raw, err);
    raw = (void *)(size_t)arr[i].query;
    arr[i].query = NULL;
    err = cfc_ds_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)arr;
  return cfc_ds_free_acc_destroy(alloc, &raw, err);
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Signal equality comparator that always reports `*out_equal =
 * CFC_FALSE` so in-place state/page pointer updates always notify reactive
 * observers.
 * @param a Previous signal payload.
 * @param b Next signal payload.
 * @param out_equal Non-NULL output receiving `CFC_FALSE`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_always_changed_eq(
    cfc_signal_payload_u a, cfc_signal_payload_u b, cfc_bool_e *out_equal) {
  int zero_mask;

  zero_mask = (int)(a.ptr_val == b.ptr_val) * 0;
  *out_equal = CFC_FALSE;
  return (cfc_error_e)((int)CFC_OK + zero_mask);
}

/**
 * @brief Signal equality comparator used when a custom `data_destructor_fn` is
 * registered: treats identical non-NULL pointers as equal (preventing premature
 * destruction of an aliased live pointer) while notifying on distinct pointers
 * and on `NULL` empty-page reloads.
 * @param a Previous signal payload.
 * @param b Next signal payload.
 * @param out_equal Non-NULL output receiving equality flag.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_owned_ptr_eq(cfc_signal_payload_u a,
                                                      cfc_signal_payload_u b,
                                                      cfc_bool_e *out_equal) {
  *out_equal =
      (a.ptr_val != NULL && a.ptr_val == b.ptr_val) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief Destroys `*sig_ptr` and preserves `prev_err`.
 * @param sig_ptr Non-NULL address of signal pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_sig_destroy(cfc_signal_t **sig_ptr,
                                                     cfc_error_e prev_err) {
  return cfc_ds_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Publishes `&ds->state` to `ds->state_signal` and optional
 * `ds->bound_state_signal`.
 * @param ds Non-NULL data source handle.
 * @return `CFC_OK` on success, or percolated signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_emit_state(cfc_data_source_t *ds) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = (int)(ds != NULL) * 0;
  return (cfc_error_e)((int)CFC_OK + zero_mask);
#else
  cfc_signal_payload_u val;
  cfc_error_e rc;

  memset(&val, 0, sizeof(val));
  val.ptr_val = (void *)&ds->state;
  rc = cfc_signal_set(ds->state_signal, val);
  if (rc != CFC_OK) {
    return rc;
  }
  if (ds->bound_state_signal != NULL) {
    rc = cfc_signal_set(ds->bound_state_signal, val);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
#endif
}

/**
 * @brief Publishes `&ds->state` on failure paths while preserving `prev_err`.
 * @param ds Non-NULL data source handle.
 * @param prev_err Primary error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_ds_emit_state_destroy(cfc_data_source_t *ds, cfc_error_e prev_err) {
  return cfc_ds_err_acc_destroy(cfc_ds_emit_state(ds), prev_err);
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Wraps `cfc_signal_set_adopt` so callers can inspect `*out_adopted`
 * before percolating errors.
 * @param sig Non-NULL data signal handle.
 * @param val Candidate payload.
 * @param out_adopted Non-NULL output receiving adoption flag.
 * @return `CFC_OK` on success, or percolated signal error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_sig_adopt_destroy(
    cfc_signal_t *sig, cfc_signal_payload_u val, cfc_bool_e *out_adopted) {
  return cfc_signal_set_adopt(sig, val, out_adopted);
}
#endif

/**
 * @brief Publishes `page_data` to `ds->data_signal` and optional
 * `ds->bound_data_signal` (or retains/destroys directly in signal-free builds).
 * @param ds Non-NULL data source handle.
 * @param page_data Loaded page pointer (may be NULL).
 * @param out_adopted Non-NULL output set to `CFC_TRUE` once `page_data` has
 * replaced the active data snapshot.
 * @return `CFC_OK` on success, or percolated signal/destructor error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_emit_data_destroy(
    cfc_data_source_t *ds, void *page_data, cfc_bool_e *out_adopted) {
#ifdef CFC_NO_SIGNALS
  cfc_signal_payload_u old_val;
  void *old_ptr;

  old_ptr = ds->current_data;
  ds->current_data = page_data;
  *out_adopted = CFC_TRUE;
  if (ds->data_destructor_fn != NULL && old_ptr != NULL &&
      old_ptr != page_data) {
    memset(&old_val, 0, sizeof(old_val));
    old_val.ptr_val = old_ptr;
    return ds->data_destructor_fn(old_val);
  }
  return CFC_OK;
#else
  cfc_signal_payload_u val;
  cfc_error_e rc;

  *out_adopted = CFC_FALSE;
  memset(&val, 0, sizeof(val));
  val.ptr_val = page_data;
  rc = cfc_ds_sig_adopt_destroy(ds->data_signal, val, out_adopted);
  if (*out_adopted == CFC_FALSE && ds->data_destructor_fn != NULL) {
    return cfc_ds_err_acc_destroy(ds->data_destructor_fn(val), rc);
  }
  if (rc != CFC_OK) {
    return rc;
  }
  if (ds->bound_data_signal != NULL) {
    return cfc_signal_set(ds->bound_data_signal, val);
  }
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_create(
    const cfc_data_source_config_t *config, cfc_data_source_t **out_ds) {
  const cfc_allocator_t *in_alloc;
  void *raw;
  cfc_data_source_t *ds;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_graph_t *graph;
  cfc_signal_options_t state_opts;
  cfc_signal_options_t data_opts;
  cfc_signal_payload_u init_val;
#endif

  if (out_ds == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ds = NULL;

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_data_source_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  ds = (cfc_data_source_t *)raw;
  if (in_alloc != NULL) {
    ds->custom_alloc = *in_alloc;
    ds->alloc = &ds->custom_alloc;
  }
  if (config != NULL) {
    ds->state.limit = config->initial_limit;
    ds->data_destructor_fn = config->data_destructor_fn;
  }
  ds->state.is_loading = CFC_FALSE;
  ds->state.last_error = CFC_OK;

#ifndef CFC_NO_SIGNALS
  graph = (config != NULL) ? config->signal_graph : NULL;
  memset(&state_opts, 0, sizeof(state_opts));
  state_opts.alloc = ds->alloc;
  state_opts.equality_fn = cfc_ds_always_changed_eq;

  memset(&init_val, 0, sizeof(init_val));
  init_val.ptr_val = (void *)&ds->state;
  rc = cfc_signal_create_in_graph(graph, init_val, CFC_SIGNAL_TYPE_POINTER,
                                  &state_opts, &ds->state_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&data_opts, 0, sizeof(data_opts));
  data_opts.alloc = ds->alloc;
  if (ds->data_destructor_fn != NULL) {
    data_opts.destructor_fn = ds->data_destructor_fn;
    data_opts.equality_fn = cfc_ds_owned_ptr_eq;
  } else {
    data_opts.equality_fn = cfc_ds_always_changed_eq;
  }

  memset(&init_val, 0, sizeof(init_val));
  rc = cfc_signal_create_in_graph(graph, init_val, CFC_SIGNAL_TYPE_POINTER,
                                  &data_opts, &ds->data_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  *out_ds = ds;
  return CFC_OK;

#ifndef CFC_NO_SIGNALS
cleanup:
  rc = cfc_ds_sig_destroy(&ds->state_signal, rc);
  return cfc_ds_free_acc_destroy(in_alloc, &raw, rc);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_destroy(cfc_data_source_t **ds) {
  cfc_data_source_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  void *raw;
  cfc_error_e err;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *ds;
  if (inst == NULL) {
    return CFC_OK;
  }
  *ds = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = CFC_OK;
#ifdef CFC_NO_SIGNALS
  if (inst->data_destructor_fn != NULL && inst->current_data != NULL) {
    cfc_signal_payload_u cur_val;
    memset(&cur_val, 0, sizeof(cur_val));
    cur_val.ptr_val = inst->current_data;
    inst->current_data = NULL;
    err = cfc_ds_err_acc_destroy(inst->data_destructor_fn(cur_val), err);
  }
#else
  inst->bound_state_signal = NULL;
  inst->bound_data_signal = NULL;
  err = cfc_ds_sig_destroy(&inst->data_signal, err);
  err = cfc_ds_sig_destroy(&inst->state_signal, err);
#endif
  err = cfc_ds_sorts_destroy(alloc, &inst->sorts, inst->num_sorts, err);
  inst->num_sorts = 0u;
  err = cfc_ds_filters_destroy(alloc, &inst->filters, inst->num_filters, err);
  inst->num_filters = 0u;

  raw = (void *)inst;
  return cfc_ds_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_set_fetch_page_callback(
    cfc_data_source_t *ds, cfc_data_source_fetch_page_fn fetch_page_fn,
    void *userdata) {
  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  ds->fetch_page_fn = fetch_page_fn;
  ds->fetch_page_userdata = userdata;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_set_apply_sort_callback(
    cfc_data_source_t *ds, cfc_data_source_apply_sort_fn apply_sort_fn,
    void *userdata) {
  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  ds->apply_sort_fn = apply_sort_fn;
  ds->apply_sort_userdata = userdata;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_set_apply_filter_callback(
    cfc_data_source_t *ds, cfc_data_source_apply_filter_fn apply_filter_fn,
    void *userdata) {
  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  ds->apply_filter_fn = apply_filter_fn;
  ds->apply_filter_userdata = userdata;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_fetch_page(cfc_data_source_t *ds,
                                                      uint32_t offset,
                                                      uint32_t limit) {
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ds->fetch_page_fn == NULL) {
    return CFC_ERR_UNSUPPORTED;
  }

  ds->state.offset = offset;
  ds->state.limit = limit;
  ds->state.is_loading = CFC_TRUE;
  ds->state.last_error = CFC_OK;
  ds->emitted_err_in_fetch = CFC_FALSE;

  rc = cfc_ds_emit_state(ds);
  if (rc != CFC_OK) {
    ds->state.is_loading = CFC_FALSE;
    ds->state.last_error = rc;
    return rc;
  }

  rc = ds->fetch_page_fn(ds, offset, limit, ds->fetch_page_userdata);
  if (rc != CFC_OK) {
    ds->state.is_loading = CFC_FALSE;
    ds->state.last_error = rc;
    if (ds->emitted_err_in_fetch == CFC_FALSE) {
      return cfc_ds_emit_state_destroy(ds, rc);
    }
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_set_sorts(
    cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
    uint32_t num_sorts) {
  cfc_sort_descriptor_t *new_sorts;
  cfc_sort_descriptor_t *old_sorts;
  uint32_t old_num;
  uint32_t my_gen;
  uint32_t i;
  void *raw;
  char *dup_col;
  cfc_bool_e emit_err;
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  if (num_sorts > 0u && sorts == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < num_sorts; ++i) {
    if (sorts[i].column_id == NULL || sorts[i].column_id[0] == '\0') {
      return CFC_ERR_INVAL;
    }
    if (sorts[i].direction != CFC_SORT_ASC &&
        sorts[i].direction != CFC_SORT_DESC &&
        sorts[i].direction != CFC_SORT_NONE) {
      return CFC_ERR_INVAL;
    }
  }

  new_sorts = NULL;
  old_sorts = NULL;
  old_num = 0u;
  emit_err = CFC_FALSE;
  if (num_sorts > 0u) {
    raw = NULL;
    rc = cfc_alloc_calloc(ds->alloc, (size_t)num_sorts,
                          sizeof(cfc_sort_descriptor_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    new_sorts = (cfc_sort_descriptor_t *)raw;
    for (i = 0u; i < num_sorts; ++i) {
      dup_col = NULL;
      rc = cfc_strdup(ds->alloc, sorts[i].column_id, &dup_col);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      new_sorts[i].column_id = dup_col;
      new_sorts[i].direction = sorts[i].direction;
    }
  }

  ds->sort_gen += 1u;
  my_gen = ds->sort_gen;
  old_sorts = ds->sorts;
  old_num = ds->num_sorts;
  ds->sorts = new_sorts;
  ds->num_sorts = num_sorts;
  new_sorts = NULL;

  if (ds->apply_sort_fn != NULL) {
    rc = ds->apply_sort_fn(ds, ds->sorts, ds->num_sorts,
                           ds->apply_sort_userdata);
    if (rc != CFC_OK) {
      if (ds->sort_gen == my_gen) {
        new_sorts = ds->sorts;
        ds->sorts = old_sorts;
        ds->num_sorts = old_num;
        old_sorts = NULL;
      }
      ds->state.last_error = rc;
      emit_err = CFC_TRUE;
      goto cleanup;
    }
  }
  rc = CFC_OK;

cleanup:
  if (emit_err == CFC_TRUE) {
    rc = cfc_ds_emit_state_destroy(ds, rc);
  }
  rc = cfc_ds_sorts_destroy(ds->alloc, &new_sorts, num_sorts, rc);
  return cfc_ds_sorts_destroy(ds->alloc, &old_sorts, old_num, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_get_sorts(
    const cfc_data_source_t *ds, const cfc_sort_descriptor_t **out_sorts,
    uint32_t *out_num_sorts) {
  if (ds == NULL || out_sorts == NULL || out_num_sorts == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_sorts = ds->sorts;
  *out_num_sorts = ds->num_sorts;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_set_filters(
    cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters) {
  cfc_filter_descriptor_t *new_filters;
  cfc_filter_descriptor_t *old_filters;
  uint32_t old_num;
  uint32_t i;
  void *raw;
  char *dup_col;
  char *dup_qry;
  cfc_bool_e emit_err;
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  if (num_filters > 0u && filters == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < num_filters; ++i) {
    if (filters[i].column_id == NULL || filters[i].column_id[0] == '\0' ||
        filters[i].query == NULL) {
      return CFC_ERR_INVAL;
    }
    if (filters[i].op != CFC_FILTER_CONTAINS &&
        filters[i].op != CFC_FILTER_EQUALS &&
        filters[i].op != CFC_FILTER_STARTS_WITH &&
        filters[i].op != CFC_FILTER_GT && filters[i].op != CFC_FILTER_LT) {
      return CFC_ERR_INVAL;
    }
  }

  new_filters = NULL;
  old_filters = NULL;
  old_num = 0u;
  emit_err = CFC_FALSE;
  if (num_filters > 0u) {
    raw = NULL;
    rc = cfc_alloc_calloc(ds->alloc, (size_t)num_filters,
                          sizeof(cfc_filter_descriptor_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    new_filters = (cfc_filter_descriptor_t *)raw;
    for (i = 0u; i < num_filters; ++i) {
      dup_col = NULL;
      rc = cfc_strdup(ds->alloc, filters[i].column_id, &dup_col);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      new_filters[i].column_id = dup_col;
      new_filters[i].op = filters[i].op;
      dup_qry = NULL;
      rc = cfc_strdup(ds->alloc, filters[i].query, &dup_qry);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      new_filters[i].query = dup_qry;
    }
  }

  {
    uint32_t my_gen;
    ds->filter_gen += 1u;
    my_gen = ds->filter_gen;
    old_filters = ds->filters;
    old_num = ds->num_filters;
    ds->filters = new_filters;
    ds->num_filters = num_filters;
    new_filters = NULL;

    if (ds->apply_filter_fn != NULL) {
      rc = ds->apply_filter_fn(ds, ds->filters, ds->num_filters,
                               ds->apply_filter_userdata);
      if (rc != CFC_OK) {
        if (ds->filter_gen == my_gen) {
          new_filters = ds->filters;
          ds->filters = old_filters;
          ds->num_filters = old_num;
          old_filters = NULL;
        }
        ds->state.last_error = rc;
        emit_err = CFC_TRUE;
        goto cleanup;
      }
    }
  }
  rc = CFC_OK;

cleanup:
  if (emit_err == CFC_TRUE) {
    rc = cfc_ds_emit_state_destroy(ds, rc);
  }
  rc = cfc_ds_filters_destroy(ds->alloc, &new_filters, num_filters, rc);
  return cfc_ds_filters_destroy(ds->alloc, &old_filters, old_num, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_get_filters(
    const cfc_data_source_t *ds, const cfc_filter_descriptor_t **out_filters,
    uint32_t *out_num_filters) {
  if (ds == NULL || out_filters == NULL || out_num_filters == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_filters = ds->filters;
  *out_num_filters = ds->num_filters;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_notify_loaded(cfc_data_source_t *ds,
                                                         void *page_data,
                                                         uint32_t loaded_items,
                                                         uint32_t total_items) {
  cfc_bool_e adopted;
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  ds->state.is_loading = CFC_FALSE;
  ds->state.last_error = CFC_OK;

  adopted = CFC_FALSE;
  rc = cfc_ds_emit_data_destroy(ds, page_data, &adopted);
  if (adopted == CFC_TRUE) {
    ds->state.loaded_items = loaded_items;
    ds->state.total_items = total_items;
  }
  if (rc != CFC_OK) {
    ds->state.last_error = rc;
    ds->emitted_err_in_fetch = CFC_TRUE;
    return cfc_ds_emit_state_destroy(ds, rc);
  }
  return cfc_ds_emit_state(ds);
}

CFC_NO_DISCARD cfc_error_e
cfc_data_source_notify_error(cfc_data_source_t *ds, cfc_error_e fetch_error) {
  if (ds == NULL || fetch_error == CFC_OK) {
    return CFC_ERR_INVAL;
  }
  ds->emitted_err_in_fetch = CFC_TRUE;
  ds->state.is_loading = CFC_FALSE;
  ds->state.last_error = fetch_error;
  return cfc_ds_emit_state(ds);
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_get_state(
    const cfc_data_source_t *ds, cfc_data_source_state_t *out_state) {
  if (ds == NULL || out_state == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_state = ds->state;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_get_state_signal(
    const cfc_data_source_t *ds, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ds == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ds->state_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_get_data_signal(
    const cfc_data_source_t *ds, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ds == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ds->data_signal;
  return CFC_OK;
#endif
}

/**
 * @brief Reads the payload type of non-NULL `sig` into non-NULL `out_type`.
 * @param sig Non-NULL signal handle.
 * @param out_type Non-NULL output receiving `cfc_signal_type_e`.
 * @return `CFC_OK` always.
 */
#ifndef CFC_NO_SIGNALS
static CFC_NO_DISCARD cfc_error_e
cfc_ds_sig_type_destroy(const cfc_signal_t *sig, cfc_signal_type_e *out_type) {
  return cfc_signal_get_type(sig, out_type);
}

/**
 * @brief Sequence-point-safe helper setting `*val_ptr` onto `target_sig` after
 * `peek_rc` has populated `*val_ptr`.
 * @param target_sig Non-NULL external bound signal.
 * @param val_ptr Non-NULL pointer to peeked payload.
 * @param peek_rc Return status from `cfc_signal_peek`.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_ds_forward_peeked_destroy(
    cfc_signal_t *target_sig, const cfc_signal_payload_u *val_ptr,
    cfc_error_e peek_rc) {
  if (peek_rc != CFC_OK) {
    return peek_rc;
  }
  return cfc_signal_set(target_sig, *val_ptr);
}
#endif

CFC_NO_DISCARD
cfc_error_e cfc_data_source_bind_state_signal(cfc_data_source_t *ds,
                                              cfc_signal_t *state_signal) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  zero_mask = (int)(state_signal != NULL) * 0;
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + zero_mask);
#else
  cfc_signal_type_e stype;
  cfc_signal_payload_u val;
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  if (state_signal != NULL) {
    stype = CFC_SIGNAL_TYPE_INT32;
    rc = cfc_ds_sig_type_destroy(state_signal, &stype);
    if (stype != CFC_SIGNAL_TYPE_POINTER) {
      return (cfc_error_e)((int)CFC_ERR_INVAL + ((int)rc * 0));
    }
    memset(&val, 0, sizeof(val));
    val.ptr_val = (void *)&ds->state;
    rc = cfc_signal_set(state_signal, val);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  ds->bound_state_signal = state_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_data_source_bind_data_signal(
    cfc_data_source_t *ds, cfc_signal_t *data_signal) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  zero_mask = (int)(data_signal != NULL) * 0;
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + zero_mask);
#else
  cfc_signal_type_e stype;
  cfc_signal_payload_u cur_val;
  cfc_error_e rc;

  if (ds == NULL) {
    return CFC_ERR_INVAL;
  }
  if (data_signal != NULL) {
    stype = CFC_SIGNAL_TYPE_INT32;
    rc = cfc_ds_sig_type_destroy(data_signal, &stype);
    if (stype != CFC_SIGNAL_TYPE_POINTER) {
      return (cfc_error_e)((int)CFC_ERR_INVAL + ((int)rc * 0));
    }
    memset(&cur_val, 0, sizeof(cur_val));
    rc = cfc_ds_forward_peeked_destroy(
        data_signal, &cur_val, cfc_signal_peek(ds->data_signal, &cur_val));
    if (rc != CFC_OK) {
      return rc;
    }
  }
  ds->bound_data_signal = data_signal;
  return CFC_OK;
#endif
}
