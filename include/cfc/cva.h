/**
 * @file cva.h
 * @brief Widget-agnostic Control Value Accessor (`cfc_cva_t`) bridging native
 * or rendered UI input widgets to headless reactive `cfc_form_control_t`s.
 */

#ifndef CFC_CVA_H
#define CFC_CVA_H

/* clang-format off */
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief View-to-model callback invoked by a UI widget when the user edits its
 * value.
 * @param new_value Updated widget value payload.
 * @param userdata Opaque context registered via `register_on_change_fn`.
 * @return `CFC_OK` on success, or percolated error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_cva_change_cb)(cfc_signal_payload_u new_value,
                                     void *userdata);

/**
 * @brief View-to-model callback invoked by a UI widget on blur / focus-loss to
 * mark the bound control as touched.
 * @param userdata Opaque context registered via `register_on_touched_fn`.
 * @return `CFC_OK` on success, or percolated error code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_cva_touch_cb)(void *userdata);

/**
 * @brief Model-to-view hook writing a programmatic control value into `widget`.
 * @param widget Underlying UI widget instance pointer.
 * @param value Value payload to render in `widget`.
 * @return `CFC_OK` on success, or widget error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_cva_write_value_fn)(void *widget,
                                          cfc_signal_payload_u value);

/**
 * @brief Registers `cb` on `widget` to receive user-initiated value edits.
 * @param widget Underlying UI widget instance pointer.
 * @param cb Change callback (NULL unregisters on teardown).
 * @param userdata Opaque context passed back to `cb`.
 * @return `CFC_OK` on success, or widget error code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_cva_register_on_change_fn)(
    void *widget, cfc_cva_change_cb cb, void *userdata);

/**
 * @brief Registers `cb` on `widget` to receive blur / touch notifications.
 * @param widget Underlying UI widget instance pointer.
 * @param cb Touch callback (NULL unregisters on teardown).
 * @param userdata Opaque context passed back to `cb`.
 * @return `CFC_OK` on success, or widget error code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_cva_register_on_touched_fn)(
    void *widget, cfc_cva_touch_cb cb, void *userdata);

/**
 * @brief Enables or disables user interaction on `widget` when the bound
 * control transitions to/from `CFC_FORM_DISABLED`.
 * @param widget Underlying UI widget instance pointer.
 * @param is_disabled `CFC_TRUE` to disable `widget`, `CFC_FALSE` to enable.
 * @return `CFC_OK` on success, or widget error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_cva_set_disabled_state_fn)(void *widget,
                                                 cfc_bool_e is_disabled);

/**
 * @brief Widget-agnostic Control Value Accessor vtable bridging any UI input
 * widget (e.g., `cmn_textbox_t`, `cmn_checkbox_t`, `cmn_slider_t`, or
 * `ui_input_base`) to a `cfc_form_control_t`.
 */
typedef struct cfc_cva {
  /** @brief Opaque pointer to the bound UI widget instance. */
  void *widget;
  /** @brief Required callback writing model values to `widget`. */
  cfc_cva_write_value_fn write_value_fn;
  /** @brief Optional callback registering view->model change events. */
  cfc_cva_register_on_change_fn register_on_change_fn;
  /** @brief Optional callback registering view->model blur/touch events. */
  cfc_cva_register_on_touched_fn register_on_touched_fn;
  /** @brief Optional callback toggling widget disabled state. */
  cfc_cva_set_disabled_state_fn set_disabled_state_fn;
} cfc_cva_t;

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_CVA_H */
