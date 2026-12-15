/**
 * @file form_group.c
 * @brief Implementation of hierarchical `cfc_form_group_t`, dynamic
 * `cfc_form_array_t`, status aggregation, and `c_orm_validate` struct
 * validation.
 */

/* clang-format off */
#include <string.h>
#ifndef CFC_NO_ROOM
#include "c_orm_api.h"
#endif
#include "cfc/string_safe.h"
#include "form_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Shared `cfc_form_node_t` Traversal, Cycle-Check & Aggregation Helpers      */
/* ========================================================================== */

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*sig_ptr` if non-NULL and preserves `prev_err`.
 * @param sig_ptr Non-NULL address of signal pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fg_sig_destroy(cfc_signal_t **sig_ptr,
                                                     cfc_error_e prev_err) {
  if (*sig_ptr == NULL) {
    return prev_err;
  }
  return cfc_form_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Checks whether `target_container` appears anywhere inside `subtree`,
 * preventing cyclic `FormGroup` / `FormArray` containment.
 * @param subtree Candidate child node being inserted.
 * @param target_container Destination container pointer (`group` or `array`).
 * @param out_contains Non-NULL output set to `CFC_TRUE` if a cycle would form.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fn_contains_container(cfc_form_node_t subtree, const void *target_container,
                          cfc_bool_e *out_contains) {
  size_t i;
  cfc_bool_e hit;
  cfc_error_e rc;

  *out_contains = CFC_FALSE;
  if (subtree.type == CFC_FORM_NODE_GROUP) {
    if ((const void *)subtree.as.group == target_container) {
      *out_contains = CFC_TRUE;
      return CFC_OK;
    }
    for (i = 0u; i < subtree.as.group->count; ++i) {
      hit = CFC_FALSE;
      rc = cfc_fn_contains_container(subtree.as.group->entries[i].node,
                                     target_container, &hit);
      if (hit == CFC_TRUE) {
        *out_contains = CFC_TRUE;
        return rc;
      }
    }
  } else if (subtree.type == CFC_FORM_NODE_ARRAY) {
    if ((const void *)subtree.as.array == target_container) {
      *out_contains = CFC_TRUE;
      return CFC_OK;
    }
    for (i = 0u; i < subtree.as.array->count; ++i) {
      hit = CFC_FALSE;
      rc = cfc_fn_contains_container(subtree.as.array->items[i],
                                     target_container, &hit);
      if (hit == CFC_TRUE) {
        *out_contains = CFC_TRUE;
        return rc;
      }
    }
  }
  return CFC_OK;
}

/**
 * @brief Validates that `node` carries a valid non-NULL handle, is not already
 * attached to another parent, and does not contain `parent_container`.
 * @param node Candidate child node.
 * @param parent_container Destination `FormGroup` or `FormArray` pointer.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_CYCLE`, or `CFC_ERR_CONFLICT`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fn_check_attachable(cfc_form_node_t node, const void *parent_container) {
  cfc_bool_e has_cycle;
  cfc_error_e rc;

  if (node.type == CFC_FORM_NODE_CONTROL) {
    if (node.as.control == NULL) {
      return CFC_ERR_INVAL;
    }
    if (node.as.control->parent_ctx != NULL) {
      return CFC_ERR_CONFLICT;
    }
    return CFC_OK;
  }
  if (node.type == CFC_FORM_NODE_GROUP) {
    if (node.as.group == NULL) {
      return CFC_ERR_INVAL;
    }
    has_cycle = CFC_FALSE;
    rc = cfc_fn_contains_container(node, parent_container, &has_cycle);
    if (has_cycle == CFC_TRUE) {
      return (cfc_error_e)((int)CFC_ERR_CYCLE + ((int)rc * 0));
    }
    if (node.as.group->parent_ctx != NULL) {
      return CFC_ERR_CONFLICT;
    }
    return CFC_OK;
  }
  if (node.type == CFC_FORM_NODE_ARRAY) {
    if (node.as.array == NULL) {
      return CFC_ERR_INVAL;
    }
    has_cycle = CFC_FALSE;
    rc = cfc_fn_contains_container(node, parent_container, &has_cycle);
    if (has_cycle == CFC_TRUE) {
      return (cfc_error_e)((int)CFC_ERR_CYCLE + ((int)rc * 0));
    }
    if (node.as.array->parent_ctx != NULL) {
      return CFC_ERR_CONFLICT;
    }
    return CFC_OK;
  }
  return CFC_ERR_INVAL;
}

/**
 * @brief Attaches or clears the parent notification hook on `node`.
 * @param node Validated form node.
 * @param cb Parent notification callback (or NULL).
 * @param ctx Parent pointer (or NULL).
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_bind_parent_destroy(
    cfc_form_node_t node, cfc_form_parent_notify_fn cb, void *ctx) {
  if (node.type == CFC_FORM_NODE_CONTROL) {
    node.as.control->parent_cb = cb;
    node.as.control->parent_ctx = ctx;
  } else if (node.type == CFC_FORM_NODE_GROUP) {
    node.as.group->parent_cb = cb;
    node.as.group->parent_ctx = ctx;
  } else {
    node.as.array->parent_cb = cb;
    node.as.array->parent_ctx = ctx;
  }
  return CFC_OK;
}

/**
 * @brief Detaches `node` from its parent and optionally destroys it when
 * `owns_children == CFC_TRUE`, preserving `prev_err`.
 * @param node Non-NULL pointer to child `cfc_form_node_t`.
 * @param owns_children Destroy child handle when `CFC_TRUE`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_release_child_destroy(
    cfc_form_node_t *node, cfc_bool_e owns_children, cfc_error_e prev_err) {
  cfc_error_e err;

  err = cfc_form_err_acc_destroy(cfc_fn_bind_parent_destroy(*node, NULL, NULL),
                                 prev_err);
  if (owns_children == CFC_TRUE) {
    if (node->type == CFC_FORM_NODE_CONTROL) {
      return cfc_form_err_acc_destroy(
          cfc_form_control_destroy(&node->as.control), err);
    }
    if (node->type == CFC_FORM_NODE_GROUP) {
      return cfc_form_err_acc_destroy(cfc_form_group_destroy(&node->as.group),
                                      err);
    }
    return cfc_form_err_acc_destroy(cfc_form_array_destroy(&node->as.array),
                                    err);
  }
  return err;
}

/**
 * @brief Reads the current `cfc_form_status_e` of a validated `node`.
 * @param node Validated child node.
 * @param out_st Non-NULL output receiving child `cfc_form_status_e`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fn_read_status_destroy(cfc_form_node_t node, cfc_form_status_e *out_st) {
  if (node.type == CFC_FORM_NODE_CONTROL) {
    *out_st = node.as.control->status;
  } else if (node.type == CFC_FORM_NODE_GROUP) {
    *out_st = node.as.group->status;
  } else {
    *out_st = node.as.array->status;
  }
  return CFC_OK;
}

/**
 * @brief Folds a single child status into running aggregation counters.
 * @param st Child status.
 * @param io_enabled In/out count of non-disabled children.
 * @param io_invalid In/out flag set if any enabled child is `INVALID`.
 * @param io_pending In/out flag set if any enabled child is `PENDING`.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fn_fold_status_destroy(cfc_form_status_e st, size_t *io_enabled,
                           cfc_bool_e *io_invalid, cfc_bool_e *io_pending) {
  if (st != CFC_FORM_DISABLED) {
    *io_enabled += 1u;
    if (st == CFC_FORM_INVALID) {
      *io_invalid = CFC_TRUE;
    } else if (st == CFC_FORM_PENDING) {
      *io_pending = CFC_TRUE;
    }
  }
  return CFC_OK;
}

/**
 * @brief Resolves aggregated status from folded child counters.
 * @param total_children Total child count (`0` -> `CFC_FORM_VALID`).
 * @param enabled_count Count of non-disabled children.
 * @param has_invalid Whether any enabled child is `CFC_FORM_INVALID`.
 * @param has_pending Whether any enabled child is `CFC_FORM_PENDING`.
 * @param out_status Non-NULL output receiving aggregated status.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_finalize_agg_destroy(
    size_t total_children, size_t enabled_count, cfc_bool_e has_invalid,
    cfc_bool_e has_pending, cfc_form_status_e *out_status) {
  if (total_children == 0u) {
    *out_status = CFC_FORM_VALID;
  } else if (enabled_count == 0u) {
    *out_status = CFC_FORM_DISABLED;
  } else if (has_invalid == CFC_TRUE) {
    *out_status = CFC_FORM_INVALID;
  } else if (has_pending == CFC_TRUE) {
    *out_status = CFC_FORM_PENDING;
  } else {
    *out_status = CFC_FORM_VALID;
  }
  return CFC_OK;
}

/**
 * @brief Recursively runs `validate` / `validate_all` on `node`.
 * @param node Validated child node.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_validate_node(cfc_form_node_t node) {
  if (node.type == CFC_FORM_NODE_CONTROL) {
    return cfc_form_control_validate(node.as.control, NULL);
  }
  if (node.type == CFC_FORM_NODE_GROUP) {
    return cfc_form_group_validate_all(node.as.group, NULL);
  }
  return cfc_form_array_validate_all(node.as.array, NULL);
}

/**
 * @brief Recursively marks all leaf controls in `node` touched.
 * @param node Validated child node.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_touch_node(cfc_form_node_t node) {
  if (node.type == CFC_FORM_NODE_CONTROL) {
    return cfc_form_control_mark_as_touched(node.as.control);
  }
  if (node.type == CFC_FORM_NODE_GROUP) {
    return cfc_form_group_mark_all_as_touched(node.as.group);
  }
  return cfc_form_array_mark_all_as_touched(node.as.array);
}

/**
 * @brief Recursively resets all leaf controls in `node`.
 * @param node Validated child node.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fn_reset_node(cfc_form_node_t node) {
  if (node.type == CFC_FORM_NODE_CONTROL) {
    return cfc_form_control_reset(node.as.control);
  }
  if (node.type == CFC_FORM_NODE_GROUP) {
    return cfc_form_group_reset(node.as.group);
  }
  return cfc_form_array_reset(node.as.array);
}

/* ========================================================================== */
/* `cfc_form_group_t` Implementation                                          */
/* ========================================================================== */

/**
 * @brief Recomputes `group->status`, updates `status_signal` and
 * `is_valid_signal`, and cascades to `group->parent_cb`.
 * @param group Non-NULL form group handle.
 * @return `CFC_OK` on success, or percolated signal/parent error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fg_refresh_status(cfc_form_group_t *group) {
  size_t i;
  size_t enabled;
  cfc_bool_e has_inv;
  cfc_bool_e has_pend;
  cfc_form_status_e child_st;
  cfc_form_status_e next_st;
  cfc_form_status_e prev_st;
  cfc_error_e rc;

  enabled = 0u;
  has_inv = CFC_FALSE;
  has_pend = CFC_FALSE;
  rc = CFC_OK;

  for (i = 0u; i < group->count; ++i) {
    child_st = CFC_FORM_VALID;
    rc = cfc_form_err_acc_destroy(
        cfc_fn_read_status_destroy(group->entries[i].node, &child_st), rc);
    rc = cfc_form_err_acc_destroy(
        cfc_fn_fold_status_destroy(child_st, &enabled, &has_inv, &has_pend),
        rc);
  }
  next_st = CFC_FORM_VALID;
  rc = cfc_form_err_acc_destroy(cfc_fn_finalize_agg_destroy(group->count,
                                                            enabled, has_inv,
                                                            has_pend, &next_st),
                                rc);

  prev_st = group->status;
  group->status = next_st;

#ifndef CFC_NO_SIGNALS
  rc = cfc_form_sig_i32_acc_destroy(group->status_signal, (int32_t)next_st, rc);
  rc = cfc_form_sig_bool_acc_destroy(
      group->is_valid_signal,
      (next_st == CFC_FORM_VALID) ? CFC_TRUE : CFC_FALSE, rc);
#endif

  if (group->parent_cb != NULL && prev_st != next_st) {
    return cfc_form_err_acc_destroy(group->parent_cb(group->parent_ctx), rc);
  }
  return rc;
}

/**
 * @brief Invokes `cfc_fg_refresh_status` while preserving `prev_err`.
 * @param group Non-NULL form group handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fg_refresh_acc_destroy(cfc_form_group_t *group, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_fg_refresh_status(group), prev_err);
}

/**
 * @brief Parent notification callback registered on children of `group`.
 * @param parent_ctx Pointer to `cfc_form_group_t`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fg_on_child_change_cb(void *parent_ctx) {
  return cfc_fg_refresh_status((cfc_form_group_t *)parent_ctx);
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*group_ptr` on creation rollback while preserving
 * `prev_err`.
 * @param group_ptr Non-NULL address of `cfc_form_group_t *`.
 * @param prev_err Primary error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fg_create_rollback_destroy(
    cfc_form_group_t **group_ptr, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_form_group_destroy(group_ptr), prev_err);
}
#endif

CFC_NO_DISCARD
cfc_error_e cfc_form_group_create(const cfc_form_container_config_t *config,
                                  cfc_form_group_t **out_group) {
  const cfc_allocator_t *in_alloc;
  void *raw;
  cfc_form_group_t *group;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_graph_t *graph;
  cfc_signal_options_t sopts;
  cfc_signal_payload_u sval;
#endif

  if (out_group == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_group = NULL;

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_form_group_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  group = (cfc_form_group_t *)raw;
  if (in_alloc != NULL) {
    group->custom_alloc = *in_alloc;
    group->alloc = &group->custom_alloc;
  }
  if (config != NULL) {
    group->owns_children = config->owns_children;
  }
  group->status = CFC_FORM_VALID;

#ifndef CFC_NO_SIGNALS
  graph = (config != NULL) ? config->signal_graph : NULL;
  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = group->alloc;

  memset(&sval, 0, sizeof(sval));
  sval.i32_val = (int32_t)CFC_FORM_VALID;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_INT32, &sopts,
                                  &group->status_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sval, 0, sizeof(sval));
  sval.bool_val = CFC_TRUE;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &group->is_valid_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  *out_group = group;
  return CFC_OK;

#ifndef CFC_NO_SIGNALS
cleanup:
  return cfc_fg_create_rollback_destroy(&group, rc);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_destroy(cfc_form_group_t **group) {
  cfc_form_group_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t i;
  void *raw;
  cfc_error_e err;

  if (group == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *group;
  if (inst == NULL) {
    return CFC_OK;
  }
  *group = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  inst->parent_cb = NULL;
  inst->parent_ctx = NULL;
  err = CFC_OK;

  for (i = 0u; i < inst->count; ++i) {
    err = cfc_fn_release_child_destroy(&inst->entries[i].node,
                                       inst->owns_children, err);
    raw = (void *)inst->entries[i].name;
    inst->entries[i].name = NULL;
    err = cfc_form_free_acc_destroy(alloc, &raw, err);
  }
  inst->count = 0u;

  raw = (void *)inst->entries;
  inst->entries = NULL;
  err = cfc_form_free_acc_destroy(alloc, &raw, err);

#ifndef CFC_NO_SIGNALS
  err = cfc_fg_sig_destroy(&inst->is_valid_signal, err);
  err = cfc_fg_sig_destroy(&inst->status_signal, err);
#endif

  raw = (void *)inst;
  return cfc_form_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_add_node(cfc_form_group_t *group,
                                                   const char *name,
                                                   cfc_form_node_t node) {
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_name;
  cfc_error_e rc;

  if (group == NULL || name == NULL || name[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < group->count; ++i) {
    if (strcmp(group->entries[i].name, name) == 0) {
      return CFC_ERR_CONFLICT;
    }
  }
  rc = cfc_fn_check_attachable(node, (const void *)group);
  if (rc != CFC_OK) {
    return rc;
  }

  if (group->count == group->cap) {
    new_cap = (group->cap == 0u) ? 4u : (group->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(group->alloc, group->entries,
                           new_cap * sizeof(cfc_form_group_entry_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    group->entries = (cfc_form_group_entry_t *)raw;
    group->cap = new_cap;
  }

  dup_name = NULL;
  rc = cfc_strdup(group->alloc, name, &dup_name);
  if (rc != CFC_OK) {
    return rc;
  }

  group->entries[group->count].name = dup_name;
  group->entries[group->count].node = node;
  group->count += 1u;
  rc = cfc_fn_bind_parent_destroy(node, cfc_fg_on_child_change_cb, group);
  rc = cfc_fg_refresh_acc_destroy(group, rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  group->count -= 1u;
  raw = (void *)dup_name;
  rc = cfc_form_err_acc_destroy(cfc_fn_bind_parent_destroy(node, NULL, NULL),
                                rc);
  rc = cfc_fg_refresh_acc_destroy(group, rc);
  return cfc_form_free_acc_destroy(group->alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_add_control(
    cfc_form_group_t *group, const char *name, cfc_form_control_t *ctrl) {
  cfc_form_node_t node;
  cfc_error_e rc;

  rc = cfc_form_node_from_control(ctrl, &node);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_form_group_add_node(group, name, node);
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_remove(cfc_form_group_t *group,
                                                 const char *name) {
  size_t i;
  size_t j;
  void *name_raw;
  cfc_form_node_t removed;
  cfc_error_e rc;

  if (group == NULL || name == NULL || name[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < group->count; ++i) {
    if (strcmp(group->entries[i].name, name) == 0) {
      name_raw = (void *)group->entries[i].name;
      removed = group->entries[i].node;
      for (j = i; j + 1u < group->count; ++j) {
        group->entries[j] = group->entries[j + 1u];
      }
      group->count -= 1u;
      rc = cfc_fn_release_child_destroy(&removed, group->owns_children, CFC_OK);
      rc = cfc_form_free_acc_destroy(group->alloc, &name_raw, rc);
      return cfc_fg_refresh_acc_destroy(group, rc);
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_group_get_node(const cfc_form_group_t *group, const char *name,
                        cfc_form_node_t *out_node) {
  size_t i;

  if (group == NULL || name == NULL || out_node == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_node, 0, sizeof(*out_node));
  for (i = 0u; i < group->count; ++i) {
    if (strcmp(group->entries[i].name, name) == 0) {
      *out_node = group->entries[i].node;
      return CFC_OK;
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_group_get_control(const cfc_form_group_t *group, const char *name,
                           cfc_form_control_t **out_ctrl) {
  cfc_form_node_t node;
  cfc_error_e rc;

  if (out_ctrl != NULL) {
    *out_ctrl = NULL;
  }
  if (group == NULL || name == NULL || out_ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_form_group_get_node(group, name, &node);
  if (rc != CFC_OK) {
    return rc;
  }
  if (node.type != CFC_FORM_NODE_CONTROL) {
    return CFC_ERR_INVAL;
  }
  *out_ctrl = node.as.control;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_get_status(
    const cfc_form_group_t *group, cfc_form_status_e *out_status) {
  if (group == NULL || out_status == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_status = group->status;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_group_is_valid(const cfc_form_group_t *group, cfc_bool_e *out_valid) {
  if (group == NULL || out_valid == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_valid = (group->status == CFC_FORM_VALID) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_validate_all(
    cfc_form_group_t *group, cfc_form_status_e *out_status) {
  size_t i;
  cfc_error_e rc;

  if (group == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < group->count; ++i) {
    rc = cfc_fn_validate_node(group->entries[i].node);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  if (out_status != NULL) {
    *out_status = group->status;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_group_mark_all_as_touched(cfc_form_group_t *group) {
  size_t i;
  cfc_error_e rc;

  if (group == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < group->count; ++i) {
    rc = cfc_fn_touch_node(group->entries[i].node);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_reset(cfc_form_group_t *group) {
  size_t i;
  cfc_error_e rc;

  if (group == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = CFC_OK;
  for (i = 0u; i < group->count; ++i) {
    rc = cfc_fn_reset_node(group->entries[i].node);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  return cfc_fg_refresh_acc_destroy(group, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_get_status_signal(
    const cfc_form_group_t *group, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (group == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = group->status_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_get_is_valid_signal(
    const cfc_form_group_t *group, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (group == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = group->is_valid_signal;
  return CFC_OK;
#endif
}

#ifndef CFC_NO_ROOM
/**
 * @brief Looks up a direct leaf `cfc_form_control_t` by `name` on `group`,
 * setting `*out_is_non_ctrl = CFC_TRUE` if `name` maps to a sub-group/array.
 * @param group Non-NULL form group handle.
 * @param name Non-NULL column/field name.
 * @param out_ctrl Non-NULL output receiving leaf control (or NULL if absent).
 * @param out_is_non_ctrl Non-NULL output set to `CFC_TRUE` on non-control node.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fg_find_ctrl_opt_destroy(
    const cfc_form_group_t *group, const char *name,
    cfc_form_control_t **out_ctrl, cfc_bool_e *out_is_non_ctrl) {
  size_t i;

  *out_ctrl = NULL;
  *out_is_non_ctrl = CFC_FALSE;
  for (i = 0u; i < group->count; ++i) {
    if (strcmp(group->entries[i].name, name) == 0) {
      if (group->entries[i].node.type == CFC_FORM_NODE_CONTROL) {
        *out_ctrl = group->entries[i].node.as.control;
      } else {
        *out_is_non_ctrl = CFC_TRUE;
      }
      return CFC_OK;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_group_validate_orm_meta(
    cfc_form_group_t *group, const c_orm_table_meta_t *meta,
    cfc_bool_e *out_valid) {
  void *buf;
  size_t i;
  const c_orm_column_meta_t *col;
  cfc_form_control_t *ctrl;
  cfc_bool_e is_non_ctrl;
  cfc_bool_e col_ok;
  cfc_bool_e all_ok;
  cfc_bool_e orm_ok;
  const char *msg;
  cfc_error_e rc;

  if (out_valid != NULL) {
    *out_valid = CFC_FALSE;
  }
  if (group == NULL || meta == NULL || out_valid == NULL ||
      meta->struct_size == 0u) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_form_group_validate_all(group, NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  buf = NULL;
  rc = cfc_alloc_calloc(group->alloc, 1u, meta->struct_size, &buf);
  if (rc != CFC_OK) {
    return rc;
  }

  all_ok = (group->status == CFC_FORM_VALID) ? CFC_TRUE : CFC_FALSE;

  for (i = 0u; i < meta->num_columns; ++i) {
    col = &meta->columns[i];
    ctrl = NULL;
    is_non_ctrl = CFC_FALSE;
    rc = cfc_fg_find_ctrl_opt_destroy(group, col->name, &ctrl, &is_non_ctrl);
    if (is_non_ctrl == CFC_TRUE) {
      rc = CFC_ERR_INVAL;
      goto cleanup;
    }
    if (ctrl == NULL) {
      if (!col->is_nullable && !col->is_pk) {
        all_ok = CFC_FALSE;
      }
      continue;
    }

    col_ok = CFC_TRUE;
    msg = NULL;
    rc = cfc_form_orm_populate_col_destroy(ctrl, ctrl->current_value, col, buf,
                                           &col_ok, &msg);
    if (col_ok == CFC_FALSE) {
      all_ok = CFC_FALSE;
      rc = cfc_form_control_set_error(ctrl, msg);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

  orm_ok = CFC_FALSE;
  rc = cfc_form_err_acc_destroy(
      cfc_form_orm_check_valid_destroy(meta, buf, &orm_ok), rc);
  if (orm_ok == CFC_FALSE) {
    for (i = 0u; i < meta->num_relations; ++i) {
      if (meta->relations[i].type == C_ORM_RELATION_BELONGS_TO) {
        ctrl = NULL;
        is_non_ctrl = CFC_FALSE;
        rc = cfc_fg_find_ctrl_opt_destroy(group, meta->relations[i].foreign_key,
                                          &ctrl, &is_non_ctrl);
        if (ctrl != NULL) {
          rc = cfc_form_control_set_error(ctrl, "Required foreign key missing");
          if (rc != CFC_OK) {
            goto cleanup;
          }
        }
      }
    }
    *out_valid = CFC_FALSE;
    goto cleanup;
  }

  *out_valid = (all_ok == CFC_TRUE && group->status == CFC_FORM_VALID)
                   ? CFC_TRUE
                   : CFC_FALSE;

cleanup:
  return cfc_form_free_acc_destroy(group->alloc, &buf, rc);
}
#endif

/* ========================================================================== */
/* `cfc_form_array_t` Implementation                                          */
/* ========================================================================== */

/**
 * @brief Recomputes `array->status`, updates `status_signal`, and cascades to
 * `array->parent_cb`.
 * @param array Non-NULL form array handle.
 * @return `CFC_OK` on success, or percolated signal/parent error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fa_refresh_status(cfc_form_array_t *array) {
  size_t i;
  size_t enabled;
  cfc_bool_e has_inv;
  cfc_bool_e has_pend;
  cfc_form_status_e child_st;
  cfc_form_status_e next_st;
  cfc_form_status_e prev_st;
  cfc_error_e rc;

  enabled = 0u;
  has_inv = CFC_FALSE;
  has_pend = CFC_FALSE;
  rc = CFC_OK;

  for (i = 0u; i < array->count; ++i) {
    child_st = CFC_FORM_VALID;
    rc = cfc_form_err_acc_destroy(
        cfc_fn_read_status_destroy(array->items[i], &child_st), rc);
    rc = cfc_form_err_acc_destroy(
        cfc_fn_fold_status_destroy(child_st, &enabled, &has_inv, &has_pend),
        rc);
  }
  next_st = CFC_FORM_VALID;
  rc = cfc_form_err_acc_destroy(cfc_fn_finalize_agg_destroy(array->count,
                                                            enabled, has_inv,
                                                            has_pend, &next_st),
                                rc);

  prev_st = array->status;
  array->status = next_st;

#ifndef CFC_NO_SIGNALS
  rc = cfc_form_sig_i32_acc_destroy(array->status_signal, (int32_t)next_st, rc);
#endif

  if (array->parent_cb != NULL && prev_st != next_st) {
    return cfc_form_err_acc_destroy(array->parent_cb(array->parent_ctx), rc);
  }
  return rc;
}

/**
 * @brief Invokes `cfc_fa_refresh_status` while preserving `prev_err`.
 * @param array Non-NULL form array handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fa_refresh_acc_destroy(cfc_form_array_t *array, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_fa_refresh_status(array), prev_err);
}

/**
 * @brief Parent notification callback registered on children of `array`.
 * @param parent_ctx Pointer to `cfc_form_array_t`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fa_on_child_change_cb(void *parent_ctx) {
  return cfc_fa_refresh_status((cfc_form_array_t *)parent_ctx);
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*array_ptr` on creation rollback while preserving
 * `prev_err`.
 * @param array_ptr Non-NULL address of `cfc_form_array_t *`.
 * @param prev_err Primary error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fa_create_rollback_destroy(
    cfc_form_array_t **array_ptr, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_form_array_destroy(array_ptr), prev_err);
}
#endif

CFC_NO_DISCARD
cfc_error_e cfc_form_array_create(const cfc_form_container_config_t *config,
                                  cfc_form_array_t **out_array) {
  const cfc_allocator_t *in_alloc;
  void *raw;
  cfc_form_array_t *array;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_graph_t *graph;
  cfc_signal_options_t sopts;
  cfc_signal_payload_u sval;
#endif

  if (out_array == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_array = NULL;

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_form_array_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  array = (cfc_form_array_t *)raw;
  if (in_alloc != NULL) {
    array->custom_alloc = *in_alloc;
    array->alloc = &array->custom_alloc;
  }
  if (config != NULL) {
    array->owns_children = config->owns_children;
  }
  array->status = CFC_FORM_VALID;

#ifndef CFC_NO_SIGNALS
  graph = (config != NULL) ? config->signal_graph : NULL;
  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = array->alloc;

  memset(&sval, 0, sizeof(sval));
  sval.i32_val = (int32_t)CFC_FORM_VALID;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_INT32, &sopts,
                                  &array->status_signal);
  if (rc != CFC_OK) {
    return cfc_fa_create_rollback_destroy(&array, rc);
  }
#endif

  *out_array = array;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_destroy(cfc_form_array_t **array) {
  cfc_form_array_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t i;
  void *raw;
  cfc_error_e err;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *array;
  if (inst == NULL) {
    return CFC_OK;
  }
  *array = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  inst->parent_cb = NULL;
  inst->parent_ctx = NULL;
  err = CFC_OK;

  for (i = 0u; i < inst->count; ++i) {
    err =
        cfc_fn_release_child_destroy(&inst->items[i], inst->owns_children, err);
  }
  inst->count = 0u;

  raw = (void *)inst->items;
  inst->items = NULL;
  err = cfc_form_free_acc_destroy(alloc, &raw, err);

#ifndef CFC_NO_SIGNALS
  err = cfc_fg_sig_destroy(&inst->status_signal, err);
#endif

  raw = (void *)inst;
  return cfc_form_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_insert_at(cfc_form_array_t *array,
                                                    size_t index,
                                                    cfc_form_node_t node) {
  size_t new_cap;
  size_t k;
  void *raw;
  cfc_error_e rc;

  if (array == NULL || index > array->count) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_fn_check_attachable(node, (const void *)array);
  if (rc != CFC_OK) {
    return rc;
  }

  if (array->count == array->cap) {
    new_cap = (array->cap == 0u) ? 4u : (array->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(array->alloc, array->items,
                           new_cap * sizeof(cfc_form_node_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    array->items = (cfc_form_node_t *)raw;
    array->cap = new_cap;
  }

  for (k = array->count; k > index; --k) {
    array->items[k] = array->items[k - 1u];
  }
  array->items[index] = node;
  array->count += 1u;

  rc = cfc_fn_bind_parent_destroy(node, cfc_fa_on_child_change_cb, array);
  rc = cfc_fa_refresh_acc_destroy(array, rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  for (k = index; k + 1u < array->count; ++k) {
    array->items[k] = array->items[k + 1u];
  }
  array->count -= 1u;
  rc = cfc_form_err_acc_destroy(cfc_fn_bind_parent_destroy(node, NULL, NULL),
                                rc);
  return cfc_fa_refresh_acc_destroy(array, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_push(cfc_form_array_t *array,
                                               cfc_form_node_t node) {
  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_form_array_insert_at(array, array->count, node);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_remove_at(cfc_form_array_t *array,
                                                    size_t index) {
  size_t j;
  cfc_form_node_t removed;
  cfc_error_e rc;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  if (index >= array->count) {
    return CFC_ERR_NOT_FOUND;
  }
  removed = array->items[index];
  for (j = index; j + 1u < array->count; ++j) {
    array->items[j] = array->items[j + 1u];
  }
  array->count -= 1u;

  rc = cfc_fn_release_child_destroy(&removed, array->owns_children, CFC_OK);
  return cfc_form_err_acc_destroy(cfc_fa_refresh_status(array), rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_clear(cfc_form_array_t *array) {
  size_t i;
  size_t n;
  cfc_error_e err;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  n = array->count;
  array->count = 0u;
  err = CFC_OK;
  for (i = 0u; i < n; ++i) {
    err = cfc_fn_release_child_destroy(&array->items[i], array->owns_children,
                                       err);
  }
  return cfc_form_err_acc_destroy(cfc_fa_refresh_status(array), err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_get_node(
    const cfc_form_array_t *array, size_t index, cfc_form_node_t *out_node) {
  if (array == NULL || out_node == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_node, 0, sizeof(*out_node));
  if (index >= array->count) {
    return CFC_ERR_NOT_FOUND;
  }
  *out_node = array->items[index];
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_count(const cfc_form_array_t *array,
                                                size_t *out_count) {
  if (array == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = array->count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_get_status(
    const cfc_form_array_t *array, cfc_form_status_e *out_status) {
  if (array == NULL || out_status == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_status = array->status;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_validate_all(
    cfc_form_array_t *array, cfc_form_status_e *out_status) {
  size_t i;
  cfc_error_e rc;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < array->count; ++i) {
    rc = cfc_fn_validate_node(array->items[i]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  if (out_status != NULL) {
    *out_status = array->status;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_form_array_mark_all_as_touched(cfc_form_array_t *array) {
  size_t i;
  cfc_error_e rc;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < array->count; ++i) {
    rc = cfc_fn_touch_node(array->items[i]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_reset(cfc_form_array_t *array) {
  size_t i;
  cfc_error_e rc;

  if (array == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = CFC_OK;
  for (i = 0u; i < array->count; ++i) {
    rc = cfc_fn_reset_node(array->items[i]);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  return cfc_fa_refresh_acc_destroy(array, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_array_get_status_signal(
    const cfc_form_array_t *array, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (array == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = array->status_signal;
  return CFC_OK;
#endif
}
