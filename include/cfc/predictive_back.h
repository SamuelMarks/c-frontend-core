/**
 * @file predictive_back.h
 * @brief Headless predictive-back edge-swipe gesture state machine emitting
 * normalized progress and commit signals with optional router integration.
 */

#ifndef CFC_PREDICTIVE_BACK_H
#define CFC_PREDICTIVE_BACK_H

/* clang-format off */
#include "cfc/export.h"
#include "cfc/types.h"
#include "cfc/error.h"
#include "cfc/memory.h"
#include "cfc/router.h"
#ifndef CFC_NO_SIGNALS
#include "cfc/signals.h"
#endif
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Screen edge policy initiating predictive-back gestures.
 */
typedef enum cfc_swipe_edge {
  /** @brief Start edge (left edge in LTR, right edge when is_rtl == CFC_TRUE).
   */
  CFC_SWIPE_EDGE_START = 0,
  /** @brief Physical left screen edge regardless of RTL setting. */
  CFC_SWIPE_EDGE_LEFT = 1,
  /** @brief Physical right screen edge regardless of RTL setting. */
  CFC_SWIPE_EDGE_RIGHT = 2,
  /** @brief Both left and right screen edges (Android two-edge gesture mode).
   */
  CFC_SWIPE_EDGE_BOTH = 3
} cfc_swipe_edge_e;

/**
 * @brief Threshold and layout configuration for predictive-back gestures.
 */
typedef struct cfc_predictive_back_config {
  /** @brief Maximum distance in px from trigger edge to start (<=0 -> 24.0f).
   */
  float edge_width_px;
  /** @brief Total viewport width in px for normalizing progress (<=0 ->
   * 360.0f). */
  float screen_width_px;
  /** @brief Fractional progress in (0.0f, 1.0f] required to commit (<=0 ->
   * 0.35f). */
  float commit_threshold;
  /** @brief Active trigger edge selection. */
  cfc_swipe_edge_e edge;
  /** @brief Whether layout direction is right-to-left (flips START edge). */
  cfc_bool_e is_rtl;
} cfc_predictive_back_config_t;

/**
 * @brief Creates a new headless predictive-back gesture state machine.
 * @param alloc Optional custom allocator (NULL uses active default allocator).
 * @param config Optional threshold configuration (NULL uses sensible defaults).
 * @param out_tracker Non-NULL pointer receiving allocated tracker handle.
 * @return CFC_OK on success, CFC_ERR_NOMEM on OOM, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_create(
    const cfc_allocator_t *alloc, const cfc_predictive_back_config_t *config,
    cfc_predictive_back_t **out_tracker);

/**
 * @brief Destroys a predictive-back tracker and sets `*tracker = NULL`.
 * @param tracker Non-NULL pointer to tracker handle (no-op if `*tracker ==
 * NULL`).
 * @return CFC_OK on success, or CFC_ERR_INVAL if tracker is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_predictive_back_destroy(cfc_predictive_back_t **tracker);

/**
 * @brief Updates threshold and viewport geometry configuration on a tracker.
 * @param tracker Non-NULL tracker handle.
 * @param config Non-NULL configuration structure.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_configure(
    cfc_predictive_back_t *tracker, const cfc_predictive_back_config_t *config);

/**
 * @brief Updates the right-to-left (RTL) layout direction flag on a tracker.
 * @param tracker Non-NULL tracker handle.
 * @param is_rtl CFC_TRUE for RTL, CFC_FALSE for LTR.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_predictive_back_set_rtl(cfc_predictive_back_t *tracker, cfc_bool_e is_rtl);

#ifndef CFC_NO_SIGNALS
/**
 * @brief Binds a FLOAT64 or FLOAT32 signal receiving fractional gesture
 * progress in `[0.0, 1.0]`.
 * @param tracker Non-NULL tracker handle.
 * @param progress_signal Non-NULL FLOAT64 or FLOAT32 signal.
 * @return CFC_OK on success, or CFC_ERR_INVAL if NULL or incompatible type.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_bind_progress_signal(
    cfc_predictive_back_t *tracker, cfc_signal_t *progress_signal);

/**
 * @brief Binds an INT32 (monotonic commit counter) or BOOL (set to CFC_TRUE on
 * commit) signal receiving commit notifications.
 * @param tracker Non-NULL tracker handle.
 * @param commit_signal Non-NULL INT32 or BOOL signal.
 * @return CFC_OK on success, or CFC_ERR_INVAL if NULL or incompatible type.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_bind_commit_signal(
    cfc_predictive_back_t *tracker, cfc_signal_t *commit_signal);
#endif /* !CFC_NO_SIGNALS */

/**
 * @brief Binds (or unbinds with NULL) a router that is automatically navigated
 * backward (`cfc_router_back`) when an edge swipe commits (and consulted on
 * pointer-down so gestures only arm when `can_go_back == CFC_TRUE`).
 * @param tracker Non-NULL tracker handle.
 * @param router Optional router handle (NULL unbinds).
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_bind_router(
    cfc_predictive_back_t *tracker, cfc_router_t *router);

/**
 * @brief Processes a pointer/touch-down event at viewport coordinates.
 * @param tracker Non-NULL tracker handle.
 * @param x_px Horizontal coordinate in pixels from left viewport edge.
 * @param y_px Vertical coordinate in pixels from top viewport edge.
 * @return CFC_OK on success, or an error code from bound signal updates.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_on_pointer_down(
    cfc_predictive_back_t *tracker, float x_px, float y_px);

/**
 * @brief Processes a pointer/touch-move event at viewport coordinates.
 * @param tracker Non-NULL tracker handle.
 * @param x_px Horizontal coordinate in pixels from left viewport edge.
 * @param y_px Vertical coordinate in pixels from top viewport edge.
 * @return CFC_OK on success, or an error code from bound signal updates.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_on_pointer_move(
    cfc_predictive_back_t *tracker, float x_px, float y_px);

/**
 * @brief Processes a pointer/touch-up event, committing or cancelling the
 * active gesture and resetting progress to 0.0f.
 * @param tracker Non-NULL tracker handle.
 * @param x_px Final horizontal coordinate in pixels.
 * @param y_px Final vertical coordinate in pixels.
 * @param out_committed Optional pointer receiving CFC_TRUE if committed.
 * @return CFC_OK on success, or an error code from bound signal/router calls.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_predictive_back_on_pointer_up(cfc_predictive_back_t *tracker, float x_px,
                                  float y_px, cfc_bool_e *out_committed);

/**
 * @brief Cancels any active gesture immediately and resets progress to 0.0f.
 * @param tracker Non-NULL tracker handle.
 * @return CFC_OK on success, or an error code from bound signal updates.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_predictive_back_on_pointer_cancel(cfc_predictive_back_t *tracker);

/**
 * @brief Queries whether an edge-swipe gesture is currently active.
 * @param tracker Non-NULL tracker handle.
 * @param out_active Non-NULL pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_is_active(
    const cfc_predictive_back_t *tracker, cfc_bool_e *out_active);

/**
 * @brief Retrieves the current normalized swipe progress in `[0.0f, 1.0f]`.
 * @param tracker Non-NULL tracker handle.
 * @param out_progress Non-NULL pointer receiving current progress.
 * @return CFC_OK on success, or CFC_ERR_INVAL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_predictive_back_get_progress(
    const cfc_predictive_back_t *tracker, float *out_progress);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_PREDICTIVE_BACK_H */
