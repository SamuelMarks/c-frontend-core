/**
 * @file form_wizard.c
 * @brief Multi-step validated form wizard (`cfc_wizard_t`) implementation.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "form_internal.h"
/* clang-format on */

/**
 * @brief Registered step page inside `cfc_wizard_t`.
 */
typedef struct cfc_wizard_page {
  /** @brief Owned heap copy of unique step identifier. */
  char *page_id;
  /** @brief Associated `cfc_form_group_t` validating this step. */
  cfc_form_group_t *group;
} cfc_wizard_page_t;

/**
 * @brief Concrete multi-step validated form wizard structure.
 */
struct cfc_wizard {
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or NULL). */
  const cfc_allocator_t *alloc;
  /** @brief Destroy attached page groups automatically when wizard is
   * destroyed. */
  cfc_bool_e owns_groups;
  /** @brief Dynamic array of registered step pages. */
  cfc_wizard_page_t *pages;
  /** @brief Number of registered pages. */
  size_t count;
  /** @brief Allocated capacity of `pages`. */
  size_t cap;
  /** @brief Active 0-based page index (`0` when `count == 0`). */
  size_t current_index;
  /** @brief `CFC_TRUE` once `cfc_wizard_next` succeeds on the final page. */
  cfc_bool_e is_complete;
#ifndef CFC_NO_SIGNALS
  /** @brief Owned `INT32` signal tracking `current_index`. */
  cfc_signal_t *current_index_signal;
  /** @brief Owned `BOOL` signal tracking forward step eligibility. */
  cfc_signal_t *can_next_signal;
  /** @brief Owned `BOOL` signal tracking backward step eligibility. */
  cfc_signal_t *can_prev_signal;
  /** @brief Owned `BOOL` signal tracking wizard completion. */
  cfc_signal_t *is_complete_signal;
#endif
};

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*sig_ptr` if non-NULL and preserves `prev_err`.
 * @param sig_ptr Non-NULL address of signal pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wiz_sig_destroy(cfc_signal_t **sig_ptr,
                                                      cfc_error_e prev_err) {
  if (*sig_ptr == NULL) {
    return prev_err;
  }
  return cfc_form_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Synchronizes all four reactive navigation telemetry signals on
 * `wizard`.
 * @param wizard Non-NULL wizard handle.
 * @return `CFC_OK` on success, or signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wiz_emit_signals(cfc_wizard_t *wizard) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = (int)(wizard != NULL) * 0;
  return (cfc_error_e)((int)CFC_OK + zero_mask);
#else
  cfc_bool_e can_prev;
  cfc_bool_e can_next;
  cfc_form_status_e cur_st;
  cfc_error_e rc;

  can_prev =
      (wizard->count > 0u && wizard->current_index > 0u) ? CFC_TRUE : CFC_FALSE;
  can_next = CFC_FALSE;
  if (wizard->count > 0u && wizard->is_complete == CFC_FALSE) {
    cur_st = wizard->pages[wizard->current_index].group->status;
    if (cur_st == CFC_FORM_VALID || cur_st == CFC_FORM_DISABLED) {
      can_next = CFC_TRUE;
    }
  }

  rc = cfc_form_sig_i32_acc_destroy(wizard->current_index_signal,
                                    (int32_t)wizard->current_index, CFC_OK);
  rc = cfc_form_sig_bool_acc_destroy(wizard->can_prev_signal, can_prev, rc);
  rc = cfc_form_sig_bool_acc_destroy(wizard->can_next_signal, can_next, rc);
  return cfc_form_sig_bool_acc_destroy(wizard->is_complete_signal,
                                       wizard->is_complete, rc);
#endif
}

/**
 * @brief Emits wizard signals while preserving `prev_err`.
 * @param wizard Non-NULL wizard handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_wiz_emit_acc_destroy(cfc_wizard_t *wizard, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_wiz_emit_signals(wizard), prev_err);
}

/**
 * @brief Parent notification callback fired whenever any page group's status
 * changes, updating `can_next_signal` live.
 * @param parent_ctx Pointer to `cfc_wizard_t`.
 * @return `CFC_OK` on success, or signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wiz_on_group_change_cb(void *parent_ctx) {
  return cfc_wiz_emit_signals((cfc_wizard_t *)parent_ctx);
}

/**
 * @brief Detaches and optionally destroys a page group while preserving
 * `prev_err`.
 * @param group_ptr Non-NULL address of `cfc_form_group_t *`.
 * @param owns_groups Destroy `*group_ptr` when `CFC_TRUE`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_wiz_release_group_destroy(cfc_form_group_t **group_ptr,
                              cfc_bool_e owns_groups, cfc_error_e prev_err) {
  cfc_form_group_t *g;

  g = *group_ptr;
  *group_ptr = NULL;
  g->parent_cb = NULL;
  g->parent_ctx = NULL;
  if (owns_groups == CFC_TRUE) {
    return cfc_form_err_acc_destroy(cfc_form_group_destroy(&g), prev_err);
  }
  return prev_err;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*wiz_ptr` on creation rollback while preserving `prev_err`.
 * @param wiz_ptr Non-NULL address of `cfc_wizard_t *`.
 * @param prev_err Primary creation error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_wiz_create_rollback_destroy(cfc_wizard_t **wiz_ptr, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_wizard_destroy(wiz_ptr), prev_err);
}
#endif

CFC_NO_DISCARD cfc_error_e cfc_wizard_create(const cfc_wizard_config_t *config,
                                             cfc_wizard_t **out_wizard) {
  const cfc_allocator_t *in_alloc;
  void *raw;
  cfc_wizard_t *wiz;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_graph_t *graph;
  cfc_signal_options_t sopts;
  cfc_signal_payload_u sval;
#endif

  if (out_wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_wizard = NULL;

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_wizard_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  wiz = (cfc_wizard_t *)raw;
  if (in_alloc != NULL) {
    wiz->custom_alloc = *in_alloc;
    wiz->alloc = &wiz->custom_alloc;
  }
  if (config != NULL) {
    wiz->owns_groups = config->owns_groups;
  }

#ifndef CFC_NO_SIGNALS
  graph = (config != NULL) ? config->signal_graph : NULL;
  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = wiz->alloc;

  memset(&sval, 0, sizeof(sval));
  sval.i32_val = 0;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_INT32, &sopts,
                                  &wiz->current_index_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sval, 0, sizeof(sval));
  sval.bool_val = CFC_FALSE;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &wiz->can_next_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &wiz->can_prev_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &wiz->is_complete_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  *out_wizard = wiz;
  return CFC_OK;

#ifndef CFC_NO_SIGNALS
cleanup:
  return cfc_wiz_create_rollback_destroy(&wiz, rc);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_destroy(cfc_wizard_t **wizard) {
  cfc_wizard_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t i;
  void *raw;
  cfc_error_e err;

  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *wizard;
  if (inst == NULL) {
    return CFC_OK;
  }
  *wizard = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = CFC_OK;
  for (i = 0u; i < inst->count; ++i) {
    err = cfc_wiz_release_group_destroy(&inst->pages[i].group,
                                        inst->owns_groups, err);
    raw = (void *)inst->pages[i].page_id;
    inst->pages[i].page_id = NULL;
    err = cfc_form_free_acc_destroy(alloc, &raw, err);
  }
  inst->count = 0u;

  raw = (void *)inst->pages;
  inst->pages = NULL;
  err = cfc_form_free_acc_destroy(alloc, &raw, err);

#ifndef CFC_NO_SIGNALS
  err = cfc_wiz_sig_destroy(&inst->is_complete_signal, err);
  err = cfc_wiz_sig_destroy(&inst->can_prev_signal, err);
  err = cfc_wiz_sig_destroy(&inst->can_next_signal, err);
  err = cfc_wiz_sig_destroy(&inst->current_index_signal, err);
#endif

  raw = (void *)inst;
  return cfc_form_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_add_page(cfc_wizard_t *wizard,
                                               const char *page_id,
                                               cfc_form_group_t *form_group) {
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_id;
  cfc_bool_e prev_complete;
  cfc_error_e rc;

  if (wizard == NULL || page_id == NULL || page_id[0] == '\0' ||
      form_group == NULL) {
    return CFC_ERR_INVAL;
  }
  if (form_group->parent_ctx != NULL) {
    return CFC_ERR_CONFLICT;
  }
  for (i = 0u; i < wizard->count; ++i) {
    if (strcmp(wizard->pages[i].page_id, page_id) == 0) {
      return CFC_ERR_CONFLICT;
    }
  }

  if (wizard->count == wizard->cap) {
    new_cap = (wizard->cap == 0u) ? 4u : (wizard->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(wizard->alloc, wizard->pages,
                           new_cap * sizeof(cfc_wizard_page_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    wizard->pages = (cfc_wizard_page_t *)raw;
    wizard->cap = new_cap;
  }

  dup_id = NULL;
  rc = cfc_strdup(wizard->alloc, page_id, &dup_id);
  if (rc != CFC_OK) {
    return rc;
  }

  prev_complete = wizard->is_complete;
  wizard->pages[wizard->count].page_id = dup_id;
  wizard->pages[wizard->count].group = form_group;
  wizard->count += 1u;
  wizard->is_complete = CFC_FALSE;

  form_group->parent_cb = cfc_wiz_on_group_change_cb;
  form_group->parent_ctx = wizard;
  rc = cfc_wiz_emit_signals(wizard);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  wizard->count -= 1u;
  wizard->is_complete = prev_complete;
  form_group->parent_cb = NULL;
  form_group->parent_ctx = NULL;
  rc = cfc_wiz_emit_acc_destroy(wizard, rc);
  raw = (void *)dup_id;
  return cfc_form_free_acc_destroy(wizard->alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_page_count(const cfc_wizard_t *wizard,
                                                     size_t *out_count) {
  if (wizard == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = wizard->count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_current_page(
    const cfc_wizard_t *wizard, size_t *out_index, const char **out_page_id,
    cfc_form_group_t **out_group) {
  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  if (wizard->count == 0u) {
    return CFC_ERR_NOT_FOUND;
  }
  if (out_index != NULL) {
    *out_index = wizard->current_index;
  }
  if (out_page_id != NULL) {
    *out_page_id = wizard->pages[wizard->current_index].page_id;
  }
  if (out_group != NULL) {
    *out_group = wizard->pages[wizard->current_index].group;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_is_complete(const cfc_wizard_t *wizard,
                                                  cfc_bool_e *out_complete) {
  if (wizard == NULL || out_complete == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_complete = wizard->is_complete;
  return CFC_OK;
}

/**
 * @brief Validates page `step_idx`: if invalid/pending, marks all controls on
 * that page touched and returns `CFC_ERR_VALIDATION`.
 * @param wizard Non-NULL wizard handle.
 * @param step_idx Page index (`< wizard->count`).
 * @return `CFC_OK` if `VALID` or `DISABLED`, `CFC_ERR_VALIDATION` if gated, or
 * percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_wiz_validate_step(cfc_wizard_t *wizard,
                                                        size_t step_idx) {
  cfc_form_group_t *grp;
  cfc_form_status_e st;
  cfc_error_e rc;

  grp = wizard->pages[step_idx].group;
  st = CFC_FORM_INVALID;
  rc = cfc_form_group_validate_all(grp, &st);
  if (rc != CFC_OK) {
    return rc;
  }
  if (st != CFC_FORM_VALID && st != CFC_FORM_DISABLED) {
    rc = cfc_form_group_mark_all_as_touched(grp);
    if (rc != CFC_OK) {
      return rc;
    }
    return CFC_ERR_VALIDATION;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_next(cfc_wizard_t *wizard) {
  cfc_error_e rc;

  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  if (wizard->count == 0u) {
    return CFC_ERR_EMPTY_STACK;
  }

  rc = cfc_wiz_validate_step(wizard, wizard->current_index);
  if (rc != CFC_OK) {
    return cfc_form_err_acc_destroy(cfc_wiz_emit_signals(wizard), rc);
  }

  if (wizard->current_index + 1u < wizard->count) {
    wizard->current_index += 1u;
    wizard->is_complete = CFC_FALSE;
  } else {
    wizard->is_complete = CFC_TRUE;
  }
  return cfc_wiz_emit_signals(wizard);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_prev(cfc_wizard_t *wizard) {
  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  if (wizard->count == 0u || wizard->current_index == 0u) {
    return CFC_ERR_EMPTY_STACK;
  }
  wizard->current_index -= 1u;
  wizard->is_complete = CFC_FALSE;
  return cfc_wiz_emit_signals(wizard);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_go_to_index(cfc_wizard_t *wizard,
                                                  size_t target_index) {
  size_t k;
  cfc_error_e rc;

  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  if (target_index >= wizard->count) {
    return CFC_ERR_NOT_FOUND;
  }

  while (wizard->current_index < target_index) {
    k = wizard->current_index;
    rc = cfc_wiz_validate_step(wizard, k);
    if (rc != CFC_OK) {
      return cfc_form_err_acc_destroy(cfc_wiz_emit_signals(wizard), rc);
    }
    wizard->current_index = k + 1u;
  }

  wizard->current_index = target_index;
  wizard->is_complete = CFC_FALSE;
  return cfc_wiz_emit_signals(wizard);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_reset(cfc_wizard_t *wizard) {
  size_t i;
  cfc_error_e rc;

  if (wizard == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = CFC_OK;
  for (i = 0u; i < wizard->count; ++i) {
    rc = cfc_form_group_reset(wizard->pages[i].group);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  wizard->current_index = 0u;
  wizard->is_complete = CFC_FALSE;
  return cfc_wiz_emit_acc_destroy(wizard, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_current_index_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (wizard == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = wizard->current_index_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_can_next_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (wizard == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = wizard->can_next_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_can_prev_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (wizard == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = wizard->can_prev_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_wizard_get_is_complete_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (wizard == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = wizard->is_complete_signal;
  return CFC_OK;
#endif
}
