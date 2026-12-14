/**
 * @file predictive_back.c
 * @brief Headless predictive-back edge-swipe gesture state machine emitting
 * normalized progress and commit signals with optional router integration.
 */

/* clang-format off */
#include <string.h>
#include "cfc/predictive_back.h"
#include "router_internal.h"
/* clang-format on */

/** @brief Default edge activation width in pixels. */
#define CFC_PB_DEFAULT_EDGE_PX 24.0f

/** @brief Default viewport width in pixels. */
#define CFC_PB_DEFAULT_SCREEN_PX 360.0f

/** @brief Default fractional commit threshold. */
#define CFC_PB_DEFAULT_THRESHOLD 0.35f

/**
 * @brief Concrete predictive-back tracker state structure.
 */
struct cfc_predictive_back {
  /** @brief Value-copied custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Custom allocator pointer (`&custom_alloc`, or NULL for default). */
  const cfc_allocator_t *alloc;
  /** @brief Active edge activation width in pixels (> 0). */
  float edge_width_px;
  /** @brief Total viewport width in pixels (> 0). */
  float screen_width_px;
  /** @brief Fractional commit threshold in `(0.0f, 1.0f]`. */
  float commit_threshold;
  /** @brief Configured trigger edge mode. */
  cfc_swipe_edge_e edge;
  /** @brief Whether layout direction is right-to-left. */
  cfc_bool_e is_rtl;

  /** @brief Whether a swipe gesture is currently active. */
  cfc_bool_e is_active;
  /** @brief Whether the active gesture originated from the right screen edge.
   */
  cfc_bool_e started_from_right;
  /** @brief Horizontal pointer-down origin in pixels. */
  float start_x;
  /** @brief Vertical coordinate in pixels recorded at last pointer event. */
  float last_y;
  /** @brief Current clamped fractional progress in `[0.0f, 1.0f]`. */
  float progress;
  /** @brief Monotonic commit counter emitted to INT32 commit signals. */
  int32_t commit_count;

#ifndef CFC_NO_SIGNALS
  /** @brief Optional FLOAT64 or FLOAT32 signal receiving swipe progress. */
  cfc_signal_t *progress_signal;
  /** @brief Cached signal type of progress_signal. */
  cfc_signal_type_e progress_signal_type;
  /** @brief Optional INT32 or BOOL signal receiving commit events. */
  cfc_signal_t *commit_signal;
  /** @brief Cached signal type of commit_signal. */
  cfc_signal_type_e commit_signal_type;
#endif

  /** @brief Optional router automatically navigated backward on commit. */
  cfc_router_t *bound_router;
};

/**
 * @brief Applies a configuration struct (with fallback defaults) onto tracker.
 * @param tracker Non-NULL tracker handle.
 * @param config Optional configuration struct (NULL applies defaults).
 * @return CFC_OK on success, or CFC_ERR_INVAL if edge enum or threshold > 1.0f.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pb_apply_config(cfc_predictive_back_t *tracker,
                    const cfc_predictive_back_config_t *config) {
  if (config == NULL) {
    tracker->edge_width_px = CFC_PB_DEFAULT_EDGE_PX;
    tracker->screen_width_px = CFC_PB_DEFAULT_SCREEN_PX;
    tracker->commit_threshold = CFC_PB_DEFAULT_THRESHOLD;
    tracker->edge = CFC_SWIPE_EDGE_START;
    tracker->is_rtl = CFC_FALSE;
    return CFC_OK;
  }

  if ((int)config->edge < (int)CFC_SWIPE_EDGE_START ||
      (int)config->edge > (int)CFC_SWIPE_EDGE_BOTH ||
      config->commit_threshold > 1.0f) {
    return CFC_ERR_INVAL;
  }

  tracker->edge_width_px = (config->edge_width_px > 0.0f)
                               ? config->edge_width_px
                               : CFC_PB_DEFAULT_EDGE_PX;
  tracker->screen_width_px = (config->screen_width_px > 0.0f)
                                 ? config->screen_width_px
                                 : CFC_PB_DEFAULT_SCREEN_PX;
  tracker->commit_threshold = (config->commit_threshold > 0.0f)
                                  ? config->commit_threshold
                                  : CFC_PB_DEFAULT_THRESHOLD;
  tracker->edge = config->edge;
  tracker->is_rtl = (config->is_rtl == CFC_TRUE) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

/**
 * @brief Emits `tracker->progress` to `tracker->progress_signal` if bound.
 * @param tracker Non-NULL tracker handle.
 * @return CFC_OK on success, or signal update error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pb_emit_progress(cfc_predictive_back_t *tracker) {
#ifndef CFC_NO_SIGNALS
  cfc_signal_payload_u payload;
  cfc_error_e rc;

  if (tracker->progress_signal == NULL) {
    return CFC_OK;
  }

  memset(&payload, 0, sizeof(payload));
  if (tracker->progress_signal_type == CFC_SIGNAL_TYPE_FLOAT64) {
    payload.f64_val = (double)tracker->progress;
  } else {
    payload.f32_val = tracker->progress;
  }
  rc = cfc_signal_set(tracker->progress_signal, payload);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
#else
  return (cfc_error_e)((int)CFC_OK + ((tracker == NULL) * 0));
#endif
}

/**
 * @brief Emits a commit notification to `tracker->commit_signal` if bound.
 * @param tracker Non-NULL tracker handle.
 * @return CFC_OK on success, or signal update error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pb_emit_commit(cfc_predictive_back_t *tracker) {
#ifndef CFC_NO_SIGNALS
  cfc_signal_payload_u payload;
  cfc_error_e rc;

  if (tracker->commit_signal != NULL) {
    memset(&payload, 0, sizeof(payload));
    if (tracker->commit_signal_type == CFC_SIGNAL_TYPE_INT32) {
      payload.i32_val = tracker->commit_count + 1;
    } else {
      payload.bool_val = CFC_TRUE;
    }
    rc = cfc_signal_set(tracker->commit_signal, payload);
    if (rc != CFC_OK) {
      return rc;
    }
  }
#endif
  tracker->commit_count++;
  return CFC_OK;
}

/**
 * @brief Computes clamped normalized progress in `[0.0f, 1.0f]` for x_px.
 * @param tracker Non-NULL tracker handle.
 * @param x_px Horizontal coordinate in pixels.
 * @return Clamped progress value in `[0.0f, 1.0f]`.
 */
static float cfc_pb_calc_progress(const cfc_predictive_back_t *tracker,
                                  float x_px) {
  float delta;
  float frac;

  delta = (tracker->started_from_right == CFC_TRUE) ? (tracker->start_x - x_px)
                                                    : (x_px - tracker->start_x);
  frac = delta / tracker->screen_width_px;
  if (frac < 0.0f) {
    frac = 0.0f;
  } else if (frac > 1.0f) {
    frac = 1.0f;
  }
  return frac;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_create(
    const cfc_allocator_t *alloc, const cfc_predictive_back_config_t *config,
    cfc_predictive_back_t **out_tracker) {
  cfc_predictive_back_t *t;
  cfc_error_e rc;

  if (out_tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_tracker = NULL;
  if (alloc != NULL && (alloc->malloc_fn == NULL || alloc->realloc_fn == NULL ||
                        alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  t = NULL;
  rc = cfc_alloc_calloc(alloc, 1u, sizeof(cfc_predictive_back_t), (void **)&t);
  if (rc != CFC_OK) {
    return rc;
  }
  if (alloc != NULL) {
    t->custom_alloc = *alloc;
    t->alloc = &t->custom_alloc;
  }

  rc = cfc_pb_apply_config(t, config);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_tracker = t;
  return CFC_OK;

cleanup:
  return cfc_router_free_acc_destroy(alloc, (void **)&t, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_predictive_back_destroy(cfc_predictive_back_t **tracker) {
  cfc_predictive_back_t *t;
  cfc_allocator_t local_alloc;
  const cfc_allocator_t *alloc;
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  if (*tracker == NULL) {
    return CFC_OK;
  }

  t = *tracker;
  *tracker = NULL;
  alloc = NULL;
  if (t->alloc != NULL) {
    local_alloc = t->custom_alloc;
    alloc = &local_alloc;
  }
  rc = cfc_alloc_free(alloc, (void **)&t);
  return rc;
}

CFC_NO_DISCARD cfc_error_e
cfc_predictive_back_configure(cfc_predictive_back_t *tracker,
                              const cfc_predictive_back_config_t *config) {
  cfc_error_e rc;
  if (tracker == NULL || config == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_pb_apply_config(tracker, config);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_predictive_back_set_rtl(cfc_predictive_back_t *tracker, cfc_bool_e is_rtl) {
  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  tracker->is_rtl = (is_rtl == CFC_TRUE) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

#ifndef CFC_NO_SIGNALS
CFC_NO_DISCARD cfc_error_e cfc_predictive_back_bind_progress_signal(
    cfc_predictive_back_t *tracker, cfc_signal_t *progress_signal) {
  cfc_signal_type_e stype;
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_signal_get_type(progress_signal, &stype);
  if (rc != CFC_OK) {
    return rc;
  }
  if (stype != CFC_SIGNAL_TYPE_FLOAT64 && stype != CFC_SIGNAL_TYPE_FLOAT32) {
    return CFC_ERR_INVAL;
  }

  tracker->progress_signal = progress_signal;
  tracker->progress_signal_type = stype;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_bind_commit_signal(
    cfc_predictive_back_t *tracker, cfc_signal_t *commit_signal) {
  cfc_signal_type_e stype;
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_signal_get_type(commit_signal, &stype);
  if (rc != CFC_OK) {
    return rc;
  }
  if (stype != CFC_SIGNAL_TYPE_INT32 && stype != CFC_SIGNAL_TYPE_BOOL) {
    return CFC_ERR_INVAL;
  }

  tracker->commit_signal = commit_signal;
  tracker->commit_signal_type = stype;
  return CFC_OK;
}
#endif

CFC_NO_DISCARD
cfc_error_e cfc_predictive_back_bind_router(cfc_predictive_back_t *tracker,
                                            cfc_router_t *router) {
  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  tracker->bound_router = router;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_on_pointer_down(
    cfc_predictive_back_t *tracker, float x_px, float y_px) {
  cfc_bool_e allow_left;
  cfc_bool_e allow_right;
  cfc_bool_e hit_left;
  cfc_bool_e hit_right;
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  tracker->last_y = y_px;

  if (tracker->bound_router != NULL &&
      tracker->bound_router->active_depth <= 1u) {
    tracker->is_active = CFC_FALSE;
    tracker->progress = 0.0f;
    return CFC_OK;
  }

  if (tracker->edge == CFC_SWIPE_EDGE_BOTH) {
    allow_left = CFC_TRUE;
    allow_right = CFC_TRUE;
  } else if (tracker->edge == CFC_SWIPE_EDGE_LEFT) {
    allow_left = CFC_TRUE;
    allow_right = CFC_FALSE;
  } else if (tracker->edge == CFC_SWIPE_EDGE_RIGHT) {
    allow_left = CFC_FALSE;
    allow_right = CFC_TRUE;
  } else {
    /* CFC_SWIPE_EDGE_START */
    allow_left = (tracker->is_rtl == CFC_FALSE) ? CFC_TRUE : CFC_FALSE;
    allow_right = (tracker->is_rtl == CFC_TRUE) ? CFC_TRUE : CFC_FALSE;
  }

  hit_left =
      (allow_left == CFC_TRUE && x_px >= 0.0f && x_px <= tracker->edge_width_px)
          ? CFC_TRUE
          : CFC_FALSE;
  hit_right = (allow_right == CFC_TRUE && x_px <= tracker->screen_width_px &&
               x_px >= (tracker->screen_width_px - tracker->edge_width_px))
                  ? CFC_TRUE
                  : CFC_FALSE;

  if (hit_left == CFC_FALSE && hit_right == CFC_FALSE) {
    tracker->is_active = CFC_FALSE;
    tracker->progress = 0.0f;
    return CFC_OK;
  }

  tracker->is_active = CFC_TRUE;
  tracker->started_from_right =
      (hit_right == CFC_TRUE && hit_left == CFC_FALSE) ? CFC_TRUE : CFC_FALSE;
  tracker->start_x = x_px;
  tracker->progress = 0.0f;

  rc = cfc_pb_emit_progress(tracker);
  if (rc != CFC_OK) {
    tracker->is_active = CFC_FALSE;
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_on_pointer_move(
    cfc_predictive_back_t *tracker, float x_px, float y_px) {
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  tracker->last_y = y_px;
  if (tracker->is_active == CFC_FALSE) {
    return CFC_OK;
  }

  tracker->progress = cfc_pb_calc_progress(tracker, x_px);
  rc = cfc_pb_emit_progress(tracker);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_predictive_back_on_pointer_up(cfc_predictive_back_t *tracker, float x_px,
                                  float y_px, cfc_bool_e *out_committed) {
  cfc_bool_e committed;
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  tracker->last_y = y_px;
  if (out_committed != NULL) {
    *out_committed = CFC_FALSE;
  }
  if (tracker->is_active == CFC_FALSE) {
    return CFC_OK;
  }

  tracker->progress = cfc_pb_calc_progress(tracker, x_px);
  committed =
      (tracker->progress >= tracker->commit_threshold) ? CFC_TRUE : CFC_FALSE;

  tracker->is_active = CFC_FALSE;
  tracker->progress = 0.0f;
  rc = cfc_pb_emit_progress(tracker);
  if (rc != CFC_OK) {
    return rc;
  }

  if (committed == CFC_TRUE) {
    if (tracker->bound_router != NULL) {
      rc = cfc_router_back(tracker->bound_router);
      if (rc != CFC_OK) {
        return rc;
      }
    }
    rc = cfc_pb_emit_commit(tracker);
    if (rc != CFC_OK) {
      return rc;
    }
    if (out_committed != NULL) {
      *out_committed = CFC_TRUE;
    }
  }

  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_predictive_back_on_pointer_cancel(cfc_predictive_back_t *tracker) {
  cfc_error_e rc;

  if (tracker == NULL) {
    return CFC_ERR_INVAL;
  }
  if (tracker->is_active == CFC_FALSE) {
    return CFC_OK;
  }

  tracker->is_active = CFC_FALSE;
  tracker->progress = 0.0f;
  rc = cfc_pb_emit_progress(tracker);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_is_active(
    const cfc_predictive_back_t *tracker, cfc_bool_e *out_active) {
  if (tracker == NULL || out_active == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_active = tracker->is_active;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_predictive_back_get_progress(
    const cfc_predictive_back_t *tracker, float *out_progress) {
  if (tracker == NULL || out_progress == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_progress = tracker->progress;
  return CFC_OK;
}
