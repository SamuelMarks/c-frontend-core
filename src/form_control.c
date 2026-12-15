/**
 * @file form_control.c
 * @brief Implementation of `cfc_form_control_t`, keystroke debounce, async
 * validation ticket staleness protection, and two-way `cfc_cva_t` binding.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "form_internal.h"
/* clang-format on */

/**
 * @brief Async validation completion task posted onto `ctrl->ui_dispatcher`.
 */
typedef struct cfc_fc_async_task {
  /** @brief Target form control handle. */
  cfc_form_control_t *ctrl;
  /** @brief Ticket identifier for staleness verification. */
  uint64_t ticket_id;
  /** @brief Validation outcome. */
  cfc_bool_e is_valid;
  /** @brief Optional heap-duplicated error message owned by this task. */
  char *error_msg;
} cfc_fc_async_task_t;

CFC_NO_DISCARD cfc_error_e cfc_form_node_from_control(
    cfc_form_control_t *ctrl, cfc_form_node_t *out_node) {
  if (ctrl == NULL || out_node == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_node, 0, sizeof(*out_node));
  out_node->type = CFC_FORM_NODE_CONTROL;
  out_node->as.control = ctrl;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_node_from_group(cfc_form_group_t *group,
                                                    cfc_form_node_t *out_node) {
  if (group == NULL || out_node == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_node, 0, sizeof(*out_node));
  out_node->type = CFC_FORM_NODE_GROUP;
  out_node->as.group = group;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_node_from_array(cfc_form_array_t *array,
                                                    cfc_form_node_t *out_node) {
  if (array == NULL || out_node == NULL) {
    return CFC_ERR_INVAL;
  }
  memset(out_node, 0, sizeof(*out_node));
  out_node->type = CFC_FORM_NODE_ARRAY;
  out_node->as.array = array;
  return CFC_OK;
}

/* ========================================================================== */
/* Payload Cloning, Equality, Release & Signal Helpers                        */
/* ========================================================================== */

/**
 * @brief Deep-clones a payload (duplicating `str_val` when `type == STRING`).
 * @param alloc Optional custom allocator.
 * @param type Payload type discriminator.
 * @param src Source payload.
 * @param out_dst Non-NULL output receiving cloned payload.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_clone_val(const cfc_allocator_t *alloc, cfc_signal_type_e type,
                 cfc_signal_payload_u src, cfc_signal_payload_u *out_dst) {
  char *dup;
  cfc_error_e rc;

  memset(out_dst, 0, sizeof(*out_dst));
  if (type == CFC_SIGNAL_TYPE_STRING) {
    if (src.str_val == NULL) {
      out_dst->str_val = NULL;
      return CFC_OK;
    }
    dup = NULL;
    rc = cfc_strdup(alloc, src.str_val, &dup);
    if (rc != CFC_OK) {
      return rc;
    }
    out_dst->str_val = dup;
    return CFC_OK;
  }
  *out_dst = src;
  return CFC_OK;
}

/**
 * @brief Releases an owned payload (`free` for `STRING`, `dtor` for `POINTER`).
 * @param alloc Optional custom allocator.
 * @param type Payload type discriminator.
 * @param dtor Optional `POINTER` destructor callback.
 * @param val Payload to release.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_release_val_destroy(
    const cfc_allocator_t *alloc, cfc_signal_type_e type,
    cfc_destructor_fn dtor, cfc_signal_payload_u val, cfc_error_e prev_err) {
  void *raw;

  if (type == CFC_SIGNAL_TYPE_STRING) {
    raw = (void *)val.str_val;
    return cfc_form_free_acc_destroy(alloc, &raw, prev_err);
  }
  if (type == CFC_SIGNAL_TYPE_POINTER && dtor != NULL && val.ptr_val != NULL) {
    return cfc_form_err_acc_destroy(dtor(val), prev_err);
  }
  return prev_err;
}

/**
 * @brief Compares two payloads for equality using `custom_eq` or type default.
 * @param type Payload type discriminator.
 * @param custom_eq Optional custom comparator.
 * @param a First payload.
 * @param b Second payload.
 * @param out_eq Non-NULL output receiving `CFC_TRUE` if equal.
 * @return `CFC_OK` on success, or percolated `custom_eq` error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_val_equals(cfc_signal_type_e type,
                                                    cfc_equality_fn custom_eq,
                                                    cfc_signal_payload_u a,
                                                    cfc_signal_payload_u b,
                                                    cfc_bool_e *out_eq) {
  if (custom_eq != NULL) {
    return custom_eq(a, b, out_eq);
  }
  if (type == CFC_SIGNAL_TYPE_INT32) {
    *out_eq = (a.i32_val == b.i32_val) ? CFC_TRUE : CFC_FALSE;
  } else if (type == CFC_SIGNAL_TYPE_INT64) {
    *out_eq = (a.i64_val == b.i64_val) ? CFC_TRUE : CFC_FALSE;
  } else if (type == CFC_SIGNAL_TYPE_FLOAT32) {
    *out_eq = (!(a.f32_val < b.f32_val) && !(a.f32_val > b.f32_val))
                  ? CFC_TRUE
                  : CFC_FALSE;
  } else if (type == CFC_SIGNAL_TYPE_FLOAT64) {
    *out_eq = (!(a.f64_val < b.f64_val) && !(a.f64_val > b.f64_val))
                  ? CFC_TRUE
                  : CFC_FALSE;
  } else if (type == CFC_SIGNAL_TYPE_BOOL) {
    *out_eq = (a.bool_val == b.bool_val) ? CFC_TRUE : CFC_FALSE;
  } else if (type == CFC_SIGNAL_TYPE_STRING) {
    if (a.str_val == b.str_val) {
      *out_eq = CFC_TRUE;
    } else if (a.str_val == NULL || b.str_val == NULL) {
      *out_eq = CFC_FALSE;
    } else {
      *out_eq = (strcmp(a.str_val, b.str_val) == 0) ? CFC_TRUE : CFC_FALSE;
    }
  } else {
    *out_eq = (a.ptr_val == b.ptr_val) ? CFC_TRUE : CFC_FALSE;
  }
  return CFC_OK;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Destroys `*sig_ptr` if non-NULL and preserves `prev_err`.
 * @param sig_ptr Non-NULL address of signal pointer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_sig_destroy(cfc_signal_t **sig_ptr,
                                                     cfc_error_e prev_err) {
  if (*sig_ptr == NULL) {
    return prev_err;
  }
  return cfc_form_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Synchronizes `ctrl->status`, `ctrl->error_msg`, `status_signal`,
 * `error_signal`, and cascades to `ctrl->parent_cb` if attached.
 * @param ctrl Non-NULL form control handle.
 * @param new_status Target `cfc_form_status_e`.
 * @param err_msg Optional error message (copied when non-empty; NULL clears).
 * @return `CFC_OK` on success, `CFC_ERR_NOMEM`, or percolated signal/parent
 * error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_apply_status_and_error(
    cfc_form_control_t *ctrl, cfc_form_status_e new_status,
    const char *err_msg) {
  char *dup_err;
  void *old_err;
  cfc_form_status_e prev_status;
  cfc_error_e rc;

  dup_err = NULL;
  if (err_msg != NULL && err_msg[0] != '\0') {
    rc = cfc_strdup(ctrl->alloc, err_msg, &dup_err);
    if (rc != CFC_OK) {
      return rc;
    }
  }

  old_err = (void *)ctrl->error_msg;
  ctrl->error_msg = dup_err;
  rc = cfc_form_free_acc_destroy(ctrl->alloc, &old_err, CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }

  prev_status = ctrl->status;
  ctrl->status = new_status;

#ifndef CFC_NO_SIGNALS
  rc = cfc_form_sig_str_acc_destroy(
      ctrl->error_signal, (ctrl->error_msg != NULL) ? ctrl->error_msg : "", rc);
  rc = cfc_form_sig_i32_acc_destroy(ctrl->status_signal, (int32_t)new_status,
                                    rc);
#endif

  if (ctrl->parent_cb != NULL && prev_status != new_status) {
    return cfc_form_err_acc_destroy(ctrl->parent_cb(ctrl->parent_ctx), rc);
  }
  return rc;
}

/**
 * @brief Updates `ctrl->dirty` and `dirty_signal` while preserving `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param is_dirty Target dirty flag.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise signal set result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_emit_dirty_acc_destroy(
    cfc_form_control_t *ctrl, cfc_bool_e is_dirty, cfc_error_e prev_err) {
  ctrl->dirty = is_dirty;
#ifdef CFC_NO_SIGNALS
  return prev_err;
#else
  return cfc_form_err_acc_destroy(
      cfc_signal_bool_set(ctrl->dirty_signal, is_dirty), prev_err);
#endif
}

/**
 * @brief Updates `ctrl->touched` and `touched_signal` while preserving
 * `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param is_touched Target touched flag.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise signal set result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_emit_touched_acc_destroy(
    cfc_form_control_t *ctrl, cfc_bool_e is_touched, cfc_error_e prev_err) {
  ctrl->touched = is_touched;
#ifdef CFC_NO_SIGNALS
  return prev_err;
#else
  return cfc_form_err_acc_destroy(
      cfc_signal_bool_set(ctrl->touched_signal, is_touched), prev_err);
#endif
}

/**
 * @brief Updates `value_signal` with `ctrl->current_value` while preserving
 * `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise signal set result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_emit_value_acc_destroy(cfc_form_control_t *ctrl, cfc_error_e prev_err) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  zero_mask = (int)(ctrl != NULL) * 0;
  return (cfc_error_e)((int)prev_err + zero_mask);
#else
  return cfc_form_err_acc_destroy(
      cfc_signal_set(ctrl->value_signal, ctrl->current_value), prev_err);
#endif
}

/* ========================================================================== */
/* Core Synchronous & Asynchronous Validation Execution                       */
/* ========================================================================== */

/**
 * @brief Applies an asynchronous validation ticket completion on the UI thread.
 * @param ctrl Non-NULL form control handle.
 * @param ticket_id Completed ticket identifier.
 * @param is_valid Validation outcome.
 * @param error_msg Optional error message when `is_valid == CFC_FALSE`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_finish_async_direct(cfc_form_control_t *ctrl, uint64_t ticket_id,
                           cfc_bool_e is_valid, const char *error_msg) {
  const char *eff_err;

  if (ctrl->status == CFC_FORM_DISABLED || ticket_id != ctrl->active_ticket) {
    return CFC_OK;
  }
  if (is_valid == CFC_TRUE) {
    return cfc_fc_apply_status_and_error(ctrl, CFC_FORM_VALID, NULL);
  }
  eff_err = (error_msg != NULL && error_msg[0] != '\0')
                ? error_msg
                : "Async validation failed";
  return cfc_fc_apply_status_and_error(ctrl, CFC_FORM_INVALID, eff_err);
}

/**
 * @brief UI dispatcher task runner executing `cfc_fc_finish_async_direct` and
 * freeing the heap `cfc_fc_async_task_t`.
 * @param task_arg Non-NULL `cfc_fc_async_task_t *`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_async_ui_task_cb(void *task_arg) {
  cfc_fc_async_task_t *task;
  cfc_form_control_t *ctrl;
  uint64_t tid;
  cfc_bool_e valid;
  const char *err_str;
  cfc_allocator_t local_alloc;
  const cfc_allocator_t *alloc;
  void *err_raw;
  void *task_raw;
  cfc_error_e rc;

  task = (cfc_fc_async_task_t *)task_arg;
  ctrl = task->ctrl;
  tid = task->ticket_id;
  valid = task->is_valid;
  err_str = task->error_msg;
  alloc = NULL;
  if (ctrl->alloc != NULL) {
    local_alloc = ctrl->custom_alloc;
    alloc = &local_alloc;
  }
  err_raw = (void *)task->error_msg;
  task_raw = (void *)task;

  rc = cfc_fc_finish_async_direct(ctrl, tid, valid, err_str);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  return cfc_form_free_acc_destroy(
      alloc, &task_raw, cfc_form_free_acc_destroy(alloc, &err_raw, rc));
}

/**
 * @brief Invalidates `active_ticket` and restores `prev_st` when
 * `async_validator_fn` fails on launch, preserving `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param prev_st Status prior to transitioning into `CFC_FORM_PENDING`.
 * @param prev_err Error returned by `async_validator_fn`.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_rollback_pending_destroy(
    cfc_form_control_t *ctrl, cfc_form_status_e prev_st, cfc_error_e prev_err) {
  ctrl->active_ticket += (uint64_t)1u;
  return cfc_form_err_acc_destroy(
      cfc_fc_apply_status_and_error(ctrl, prev_st, NULL), prev_err);
}

/**
 * @brief Executes synchronous and asynchronous validation on `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param ignore_disabled Evaluate validators even when `ctrl->status ==
 * CFC_FORM_DISABLED` (used by `cfc_form_control_enable` so `prev_status ==
 * CFC_FORM_DISABLED` cascades `parent_cb` on status commit).
 * @param out_status Optional output receiving resulting status.
 * @return `CFC_OK` on success, or percolated validator/signal error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_run_validation(cfc_form_control_t *ctrl, cfc_bool_e ignore_disabled,
                      cfc_form_status_e *out_status) {
  size_t i;
  cfc_bool_e is_valid;
  const char *err_msg;
  const char *eff_err;
  cfc_form_status_e prev_st;
  uint64_t ticket;
  cfc_error_e rc;

  ctrl->debounce_pending = CFC_FALSE;
  ctrl->debounce_remaining_ms = 0u;

  if (ignore_disabled == CFC_FALSE && ctrl->status == CFC_FORM_DISABLED) {
    if (out_status != NULL) {
      *out_status = CFC_FORM_DISABLED;
    }
    return CFC_OK;
  }

  /* Bump active_ticket to invalidate any prior in-flight async validation! */
  ctrl->active_ticket += (uint64_t)1u;

  for (i = 0u; i < ctrl->validator_count; ++i) {
    is_valid = CFC_TRUE;
    err_msg = NULL;
    rc = ctrl->validators[i].fn(ctrl, ctrl->current_value,
                                ctrl->validators[i].userdata, &is_valid,
                                &err_msg);
    if (rc != CFC_OK) {
      return rc;
    }
    if (is_valid == CFC_FALSE) {
      eff_err = (err_msg != NULL && err_msg[0] != '\0') ? err_msg
                                                        : "Validation failed";
      rc = cfc_fc_apply_status_and_error(ctrl, CFC_FORM_INVALID, eff_err);
      if (rc != CFC_OK) {
        return rc;
      }
      if (out_status != NULL) {
        *out_status = ctrl->status;
      }
      return CFC_OK;
    }
  }

  if (ctrl->async_validator_fn != NULL) {
    prev_st = ctrl->status;
    ticket = ctrl->active_ticket;
    rc = cfc_fc_apply_status_and_error(ctrl, CFC_FORM_PENDING, NULL);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = ctrl->async_validator_fn(ctrl, ctrl->current_value, ticket,
                                  ctrl->async_userdata);
    if (rc != CFC_OK) {
      return cfc_fc_rollback_pending_destroy(ctrl, prev_st, rc);
    }
    if (out_status != NULL) {
      *out_status = ctrl->status;
    }
    return CFC_OK;
  }

  rc = cfc_fc_apply_status_and_error(ctrl, CFC_FORM_VALID, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_status != NULL) {
    *out_status = ctrl->status;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_validate(
    cfc_form_control_t *ctrl, cfc_form_status_e *out_status) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_fc_run_validation(ctrl, CFC_FALSE, out_status);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_complete_async_validation(
    cfc_form_control_t *ctrl, uint64_t ticket_id, cfc_bool_e is_valid,
    const char *error_msg) {
  void *raw;
  cfc_fc_async_task_t *task;
  void *err_raw;
  cfc_error_e rc;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctrl->ui_dispatcher.dispatch_fn != NULL) {
    raw = NULL;
    err_raw = NULL;
    rc = cfc_alloc_calloc(ctrl->alloc, 1u, sizeof(cfc_fc_async_task_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    task = (cfc_fc_async_task_t *)raw;
    task->ctrl = ctrl;
    task->ticket_id = ticket_id;
    task->is_valid = is_valid;
    if (error_msg != NULL && error_msg[0] != '\0') {
      rc = cfc_strdup(ctrl->alloc, error_msg, &task->error_msg);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      err_raw = (void *)task->error_msg;
    }
    rc = ctrl->ui_dispatcher.dispatch_fn(cfc_fc_async_ui_task_cb, task,
                                         ctrl->ui_dispatcher.ui_ctx);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    return CFC_OK;

  cleanup:
    rc = cfc_form_free_acc_destroy(ctrl->alloc, &err_raw, rc);
    return cfc_form_free_acc_destroy(ctrl->alloc, &raw, rc);
  }

  return cfc_fc_finish_async_direct(ctrl, ticket_id, is_valid, error_msg);
}

/* ========================================================================== */
/* CVA View<->Model Re-Entrancy-Guarded Callbacks                             */
/* ========================================================================== */

/**
 * @brief Invokes `ctrl->cva.write_value_fn` when a CVA is bound and not already
 * inside a CVA update callback.
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or percolated CVA error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_cva_write_guarded(cfc_form_control_t *ctrl) {
  cfc_error_e rc;

  if (ctrl->has_cva == CFC_FALSE || ctrl->in_cva_update == CFC_TRUE) {
    return CFC_OK;
  }
  ctrl->in_cva_update = CFC_TRUE;
  rc = ctrl->cva.write_value_fn(ctrl->cva.widget, ctrl->current_value);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  ctrl->in_cva_update = CFC_FALSE;
  return rc;
}

/**
 * @brief Invokes `cfc_fc_cva_write_guarded` while preserving `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise CVA write result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_cva_write_acc_destroy(cfc_form_control_t *ctrl, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_fc_cva_write_guarded(ctrl), prev_err);
}

/**
 * @brief Internal value update path shared by programmatic `set_value` and
 * CVA-initiated `on_change` events.
 * @param ctrl Non-NULL form control handle.
 * @param new_value New value payload.
 * @param from_cva `CFC_TRUE` when originated by the bound CVA widget.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_update_value_internal(
    cfc_form_control_t *ctrl, cfc_signal_payload_u new_value,
    cfc_bool_e from_cva) {
  cfc_bool_e is_eq;
  cfc_signal_payload_u cloned;
  cfc_signal_payload_u old_val;
  cfc_bool_e release_old;
  cfc_error_e err;
  cfc_error_e rc;

  is_eq = CFC_FALSE;
  rc = cfc_fc_val_equals(ctrl->value_type, ctrl->equality_fn,
                         ctrl->current_value, new_value, &is_eq);
  if (rc != CFC_OK) {
    return rc;
  }

  err = CFC_OK;
  if (is_eq == CFC_FALSE) {
    rc = cfc_fc_clone_val(ctrl->alloc, ctrl->value_type, new_value, &cloned);
    if (rc != CFC_OK) {
      return rc;
    }
    old_val = ctrl->current_value;
    ctrl->current_value = cloned;
    ctrl->active_ticket += (uint64_t)1u;
    ctrl->debounce_pending = CFC_FALSE;
    ctrl->debounce_remaining_ms = 0u;

    release_old = CFC_TRUE;
    if (ctrl->value_type == CFC_SIGNAL_TYPE_POINTER &&
        (old_val.ptr_val == ctrl->initial_value.ptr_val ||
         old_val.ptr_val == ctrl->current_value.ptr_val)) {
      release_old = CFC_FALSE;
    }
    if (release_old == CFC_TRUE) {
      err = cfc_fc_release_val_destroy(ctrl->alloc, ctrl->value_type,
                                       ctrl->destructor_fn, old_val, err);
    }

    err = cfc_fc_emit_value_acc_destroy(ctrl, err);

    if (from_cva == CFC_FALSE) {
      err = cfc_fc_cva_write_acc_destroy(ctrl, err);
    }
  }

  err = cfc_fc_emit_dirty_acc_destroy(ctrl, CFC_TRUE, err);

  if (ctrl->status == CFC_FORM_DISABLED) {
    return err;
  }

  if (ctrl->debounce_ms > 0u) {
    ctrl->active_ticket += (uint64_t)1u;
    ctrl->debounce_pending = CFC_TRUE;
    ctrl->debounce_remaining_ms = ctrl->debounce_ms;
    return cfc_form_err_acc_destroy(
        cfc_fc_apply_status_and_error(ctrl, CFC_FORM_PENDING, NULL), err);
  }

  return cfc_form_err_acc_destroy(cfc_form_control_validate(ctrl, NULL), err);
}

/**
 * @brief CVA `on_change` listener guarded by `ctrl->in_cva_update`.
 * @param new_value Updated widget value payload.
 * @param userdata Pointer to `cfc_form_control_t`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_cva_on_change_cb(cfc_signal_payload_u new_value, void *userdata) {
  cfc_form_control_t *ctrl;
  cfc_error_e rc;

  ctrl = (cfc_form_control_t *)userdata;
  if (ctrl->in_cva_update == CFC_TRUE) {
    return CFC_OK;
  }
  ctrl->in_cva_update = CFC_TRUE;
  rc = cfc_fc_update_value_internal(ctrl, new_value, CFC_TRUE);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  ctrl->in_cva_update = CFC_FALSE;
  return rc;
}

/**
 * @brief CVA `on_touched` listener marking `ctrl` touched on widget blur.
 * @param userdata Pointer to `cfc_form_control_t`.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_cva_on_touched_cb(void *userdata) {
  cfc_form_control_t *ctrl;

  ctrl = (cfc_form_control_t *)userdata;
  return cfc_form_control_mark_as_touched(ctrl);
}

/**
 * @brief Unregisters `on_change` on `ctrl->cva` while preserving `prev_err`.
 * @param ctrl Non-NULL form control handle with `register_on_change_fn !=
 * NULL`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_unreg_change_destroy(cfc_form_control_t *ctrl, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(
      ctrl->cva.register_on_change_fn(ctrl->cva.widget, NULL, NULL), prev_err);
}

/**
 * @brief Unregisters `on_touched` on `ctrl->cva` while preserving `prev_err`.
 * @param ctrl Non-NULL form control handle with `register_on_touched_fn !=
 * NULL`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_unreg_touch_destroy(cfc_form_control_t *ctrl, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(
      ctrl->cva.register_on_touched_fn(ctrl->cva.widget, NULL, NULL), prev_err);
}

/**
 * @brief Detaches any currently bound CVA callbacks from `ctrl->cva.widget`
 * while preserving `prev_err`.
 * @param ctrl Non-NULL form control handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_fc_unbind_cva_destroy(cfc_form_control_t *ctrl, cfc_error_e prev_err) {
  cfc_error_e err;

  err = prev_err;
  if (ctrl->has_cva == CFC_TRUE) {
    if (ctrl->cva.register_on_change_fn != NULL) {
      err = cfc_fc_unreg_change_destroy(ctrl, err);
    }
    if (ctrl->cva.register_on_touched_fn != NULL) {
      err = cfc_fc_unreg_touch_destroy(ctrl, err);
    }
    memset(&ctrl->cva, 0, sizeof(ctrl->cva));
    ctrl->has_cva = CFC_FALSE;
  }
  return err;
}

/* ========================================================================== */
/* Lifecycle & Public API                                                     */
/* ========================================================================== */

/**
 * @brief Destroys `*ctrl_ptr` during `cfc_form_control_create` rollback while
 * preserving `prev_err`.
 * @param ctrl_ptr Non-NULL address of `cfc_form_control_t *`.
 * @param prev_err Primary creation error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_fc_create_rollback_destroy(
    cfc_form_control_t **ctrl_ptr, cfc_error_e prev_err) {
  return cfc_form_err_acc_destroy(cfc_form_control_destroy(ctrl_ptr), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_create(
    cfc_signal_payload_u initial_value, cfc_signal_type_e value_type,
    const cfc_form_control_config_t *config, cfc_form_control_t **out_ctrl) {
  const cfc_allocator_t *in_alloc;
  cfc_destructor_fn dtor_fn;
  void *raw;
  cfc_form_control_t *ctrl;
  cfc_error_e rc;
#ifndef CFC_NO_SIGNALS
  cfc_signal_graph_t *graph;
  cfc_signal_options_t sopts;
  cfc_signal_payload_u sval;
#endif

  if (out_ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ctrl = NULL;

  if ((int)value_type < (int)CFC_SIGNAL_TYPE_POINTER ||
      (int)value_type > (int)CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_form_control_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  ctrl = (cfc_form_control_t *)raw;
  if (in_alloc != NULL) {
    ctrl->custom_alloc = *in_alloc;
    ctrl->alloc = &ctrl->custom_alloc;
  }
  ctrl->value_type = value_type;
  dtor_fn = NULL;
  if (config != NULL) {
    ctrl->equality_fn = config->equality_fn;
    dtor_fn = config->destructor_fn;
    ctrl->ui_dispatcher = config->ui_dispatcher;
    ctrl->debounce_ms = config->debounce_ms;
  }
  ctrl->status = CFC_FORM_VALID;

  rc = cfc_fc_clone_val(ctrl->alloc, value_type, initial_value,
                        &ctrl->initial_value);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_fc_clone_val(ctrl->alloc, value_type, initial_value,
                        &ctrl->current_value);
  if (rc != CFC_OK) {
    goto cleanup;
  }

#ifndef CFC_NO_SIGNALS
  graph = (config != NULL) ? config->signal_graph : NULL;
  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = ctrl->alloc;
  sopts.equality_fn = ctrl->equality_fn;

  rc = cfc_signal_create_in_graph(graph, ctrl->current_value, value_type,
                                  &sopts, &ctrl->value_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  sopts.equality_fn = NULL;
  memset(&sval, 0, sizeof(sval));
  sval.i32_val = (int32_t)CFC_FORM_VALID;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_INT32, &sopts,
                                  &ctrl->status_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sval, 0, sizeof(sval));
  sval.bool_val = CFC_FALSE;
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &ctrl->touched_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_BOOL, &sopts,
                                  &ctrl->dirty_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sval, 0, sizeof(sval));
  sval.str_val = (char *)(size_t)("");
  rc = cfc_signal_create_in_graph(graph, sval, CFC_SIGNAL_TYPE_STRING, &sopts,
                                  &ctrl->error_signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif

  ctrl->destructor_fn = dtor_fn;
  *out_ctrl = ctrl;
  return CFC_OK;

cleanup:
  return cfc_fc_create_rollback_destroy(&ctrl, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_destroy(cfc_form_control_t **ctrl) {
  cfc_form_control_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  cfc_bool_e same_ptr;
  void *raw;
  cfc_error_e err;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *ctrl;
  if (inst == NULL) {
    return CFC_OK;
  }
  *ctrl = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = cfc_fc_unbind_cva_destroy(inst, CFC_OK);
  inst->parent_cb = NULL;
  inst->parent_ctx = NULL;

#ifndef CFC_NO_SIGNALS
  err = cfc_fc_sig_destroy(&inst->error_signal, err);
  err = cfc_fc_sig_destroy(&inst->dirty_signal, err);
  err = cfc_fc_sig_destroy(&inst->touched_signal, err);
  err = cfc_fc_sig_destroy(&inst->status_signal, err);
  err = cfc_fc_sig_destroy(&inst->value_signal, err);
#endif

  same_ptr = (inst->value_type == CFC_SIGNAL_TYPE_POINTER &&
              inst->current_value.ptr_val == inst->initial_value.ptr_val)
                 ? CFC_TRUE
                 : CFC_FALSE;
  err = cfc_fc_release_val_destroy(alloc, inst->value_type, inst->destructor_fn,
                                   inst->current_value, err);
  if (same_ptr == CFC_FALSE) {
    err = cfc_fc_release_val_destroy(
        alloc, inst->value_type, inst->destructor_fn, inst->initial_value, err);
  }

  raw = (void *)inst->error_msg;
  inst->error_msg = NULL;
  err = cfc_form_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst->validators;
  inst->validators = NULL;
  err = cfc_form_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst;
  return cfc_form_free_acc_destroy(alloc, &raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_value_type(
    const cfc_form_control_t *ctrl, cfc_signal_type_e *out_type) {
  if (ctrl == NULL || out_type == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_type = ctrl->value_type;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_value(
    const cfc_form_control_t *ctrl, cfc_signal_payload_u *out_value) {
  if (ctrl == NULL || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_value = ctrl->current_value;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_set_value(
    cfc_form_control_t *ctrl, cfc_signal_payload_u new_value) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_fc_update_value_internal(ctrl, new_value, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_patch_value(
    cfc_form_control_t *ctrl, cfc_signal_payload_u new_value) {
  return cfc_form_control_set_value(ctrl, new_value);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_reset(cfc_form_control_t *ctrl) {
  cfc_signal_payload_u cloned;
  cfc_signal_payload_u old_val;
  cfc_bool_e release_old;
  cfc_error_e err;
  cfc_error_e rc;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_fc_clone_val(ctrl->alloc, ctrl->value_type, ctrl->initial_value,
                        &cloned);
  if (rc != CFC_OK) {
    return rc;
  }
  ctrl->active_ticket += (uint64_t)1u;
  ctrl->debounce_pending = CFC_FALSE;
  ctrl->debounce_remaining_ms = 0u;

  old_val = ctrl->current_value;
  ctrl->current_value = cloned;

  err = CFC_OK;
  release_old = CFC_TRUE;
  if (ctrl->value_type == CFC_SIGNAL_TYPE_POINTER &&
      old_val.ptr_val == ctrl->initial_value.ptr_val) {
    release_old = CFC_FALSE;
  }
  if (release_old == CFC_TRUE) {
    err = cfc_fc_release_val_destroy(ctrl->alloc, ctrl->value_type,
                                     ctrl->destructor_fn, old_val, err);
  }

  err = cfc_fc_emit_value_acc_destroy(ctrl, err);
  err = cfc_fc_emit_dirty_acc_destroy(ctrl, CFC_FALSE, err);
  err = cfc_fc_emit_touched_acc_destroy(ctrl, CFC_FALSE, err);
  err = cfc_fc_cva_write_acc_destroy(ctrl, err);

  if (ctrl->status == CFC_FORM_DISABLED) {
    return cfc_form_err_acc_destroy(
        cfc_fc_apply_status_and_error(ctrl, CFC_FORM_DISABLED, NULL), err);
  }
  return cfc_form_err_acc_destroy(cfc_form_control_validate(ctrl, NULL), err);
}

CFC_NO_DISCARD cfc_error_e
cfc_form_control_mark_as_touched(cfc_form_control_t *ctrl) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_fc_emit_touched_acc_destroy(ctrl, CFC_TRUE, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e
cfc_form_control_mark_as_pristine(cfc_form_control_t *ctrl) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_fc_emit_dirty_acc_destroy(ctrl, CFC_FALSE, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_disable(cfc_form_control_t *ctrl) {
  cfc_error_e rc;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctrl->has_cva == CFC_TRUE && ctrl->cva.set_disabled_state_fn != NULL) {
    rc = ctrl->cva.set_disabled_state_fn(ctrl->cva.widget, CFC_TRUE);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  ctrl->active_ticket += (uint64_t)1u;
  ctrl->debounce_pending = CFC_FALSE;
  ctrl->debounce_remaining_ms = 0u;
  return cfc_fc_apply_status_and_error(ctrl, CFC_FORM_DISABLED, NULL);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_enable(cfc_form_control_t *ctrl) {
  cfc_error_e rc;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctrl->has_cva == CFC_TRUE && ctrl->cva.set_disabled_state_fn != NULL) {
    rc = ctrl->cva.set_disabled_state_fn(ctrl->cva.widget, CFC_FALSE);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return cfc_fc_run_validation(ctrl, CFC_TRUE, NULL);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_set_error(cfc_form_control_t *ctrl,
                                                      const char *error_msg) {
  cfc_form_status_e target;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  ctrl->active_ticket += (uint64_t)1u;
  ctrl->debounce_pending = CFC_FALSE;
  ctrl->debounce_remaining_ms = 0u;

  if (ctrl->status == CFC_FORM_DISABLED) {
    return cfc_fc_apply_status_and_error(ctrl, CFC_FORM_DISABLED, error_msg);
  }
  target = (error_msg != NULL && error_msg[0] != '\0') ? CFC_FORM_INVALID
                                                       : CFC_FORM_VALID;
  return cfc_fc_apply_status_and_error(ctrl, target, error_msg);
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_error(
    const cfc_form_control_t *ctrl, const char **out_error_msg) {
  if (ctrl == NULL || out_error_msg == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_error_msg = ctrl->error_msg;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_status(
    const cfc_form_control_t *ctrl, cfc_form_status_e *out_status) {
  if (ctrl == NULL || out_status == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_status = ctrl->status;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_is_touched(
    const cfc_form_control_t *ctrl, cfc_bool_e *out_touched) {
  if (ctrl == NULL || out_touched == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_touched = ctrl->touched;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_is_dirty(
    const cfc_form_control_t *ctrl, cfc_bool_e *out_dirty) {
  if (ctrl == NULL || out_dirty == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_dirty = ctrl->dirty;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_add_validator(
    cfc_form_control_t *ctrl, cfc_validator_fn validator_fn, void *userdata) {
  size_t new_cap;
  void *raw;
  cfc_error_e rc;

  if (ctrl == NULL || validator_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctrl->validator_count == ctrl->validator_cap) {
    new_cap = (ctrl->validator_cap == 0u) ? 4u : (ctrl->validator_cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(ctrl->alloc, ctrl->validators,
                           new_cap * sizeof(cfc_form_sync_validator_entry_t),
                           &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    ctrl->validators = (cfc_form_sync_validator_entry_t *)raw;
    ctrl->validator_cap = new_cap;
  }
  ctrl->validators[ctrl->validator_count].fn = validator_fn;
  ctrl->validators[ctrl->validator_count].userdata = userdata;
  ctrl->validator_count += 1u;

  rc = cfc_form_control_validate(ctrl, NULL);
  if (rc != CFC_OK) {
    ctrl->validator_count -= 1u;
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_set_async_validator(
    cfc_form_control_t *ctrl, cfc_async_validator_fn async_validator_fn,
    void *userdata) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  ctrl->active_ticket += (uint64_t)1u;
  ctrl->async_validator_fn = async_validator_fn;
  ctrl->async_userdata = userdata;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_set_debounce_ms(
    cfc_form_control_t *ctrl, uint32_t debounce_ms) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  ctrl->debounce_ms = debounce_ms;
  if (debounce_ms == 0u && ctrl->debounce_pending == CFC_TRUE) {
    return cfc_form_control_validate(ctrl, NULL);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_debounce_ms(
    const cfc_form_control_t *ctrl, uint32_t *out_debounce_ms) {
  if (ctrl == NULL || out_debounce_ms == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_debounce_ms = ctrl->debounce_ms;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_tick(cfc_form_control_t *ctrl,
                                                 uint32_t elapsed_ms) {
  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ctrl->debounce_pending == CFC_FALSE) {
    return CFC_OK;
  }
  if (elapsed_ms >= ctrl->debounce_remaining_ms) {
    return cfc_form_control_validate(ctrl, NULL);
  }
  ctrl->debounce_remaining_ms -= elapsed_ms;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_bind_cva(cfc_form_control_t *ctrl,
                                                     const cfc_cva_t *cva) {
  cfc_bool_e change_reg;
  cfc_error_e rc;

  if (ctrl == NULL) {
    return CFC_ERR_INVAL;
  }
  if (cva != NULL && cva->write_value_fn == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_fc_unbind_cva_destroy(ctrl, CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }
  if (cva == NULL) {
    return CFC_OK;
  }

  change_reg = CFC_FALSE;
  ctrl->cva = *cva;
  ctrl->has_cva = CFC_TRUE;

  rc = cfc_fc_cva_write_guarded(ctrl);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (ctrl->cva.set_disabled_state_fn != NULL) {
    rc = ctrl->cva.set_disabled_state_fn(
        ctrl->cva.widget,
        (ctrl->status == CFC_FORM_DISABLED) ? CFC_TRUE : CFC_FALSE);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  if (ctrl->cva.register_on_change_fn != NULL) {
    rc = ctrl->cva.register_on_change_fn(ctrl->cva.widget,
                                         cfc_fc_cva_on_change_cb, ctrl);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    change_reg = CFC_TRUE;
  }
  if (ctrl->cva.register_on_touched_fn != NULL) {
    rc = ctrl->cva.register_on_touched_fn(ctrl->cva.widget,
                                          cfc_fc_cva_on_touched_cb, ctrl);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  return CFC_OK;

cleanup:
  if (change_reg == CFC_TRUE) {
    rc = cfc_fc_unreg_change_destroy(ctrl, rc);
  }
  memset(&ctrl->cva, 0, sizeof(ctrl->cva));
  ctrl->has_cva = CFC_FALSE;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_value_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ctrl == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ctrl->value_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_status_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ctrl == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ctrl->status_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_touched_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ctrl == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ctrl->touched_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_dirty_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ctrl == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ctrl->dirty_signal;
  return CFC_OK;
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_form_control_get_error_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal) {
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (ctrl == NULL || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
#ifdef CFC_NO_SIGNALS
  return CFC_ERR_UNSUPPORTED;
#else
  *out_signal = ctrl->error_signal;
  return CFC_OK;
#endif
}
