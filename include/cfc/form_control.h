/**
 * @file form_control.h
 * @brief Headless reactive `cfc_form_control_t` with synchronous/async
 * validators, keystroke debounce, two-way `cfc_cva_t` binding, and
 * `cfc_form_node_t` tagged union definition.
 */

#ifndef CFC_FORM_CONTROL_H
#define CFC_FORM_CONTROL_H

/* clang-format off */
#include <stddef.h>
#include "cfc/cva.h"
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/form_validators.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/sync.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Validation and interaction status of a `FormControl`, `FormGroup`, or
 * `FormArray`.
 */
typedef enum cfc_form_status {
  /** @brief All constraints satisfied. */
  CFC_FORM_VALID = 0,
  /** @brief One or more synchronous/asynchronous/manual constraints failed. */
  CFC_FORM_INVALID = 1,
  /** @brief Debounce or asynchronous validation is currently in flight. */
  CFC_FORM_PENDING = 2,
  /** @brief Control or container is disabled and excluded from validation. */
  CFC_FORM_DISABLED = 3
} cfc_form_status_e;

/**
 * @brief Discriminator tag for `cfc_form_node_t`.
 */
typedef enum cfc_form_node_type {
  /** @brief Leaf `cfc_form_control_t *`. */
  CFC_FORM_NODE_CONTROL = 0,
  /** @brief Keyed `cfc_form_group_t *`. */
  CFC_FORM_NODE_GROUP = 1,
  /** @brief Indexed `cfc_form_array_t *`. */
  CFC_FORM_NODE_ARRAY = 2
} cfc_form_node_type_e;

/**
 * @brief Named C89 union holding a `FormControl`, `FormGroup`, or `FormArray`
 * pointer inside `cfc_form_node_t`.
 */
typedef union cfc_form_node_handle {
  /** @brief Leaf form control pointer when `type == CFC_FORM_NODE_CONTROL`. */
  cfc_form_control_t *control;
  /** @brief Form group pointer when `type == CFC_FORM_NODE_GROUP`. */
  cfc_form_group_t *group;
  /** @brief Form array pointer when `type == CFC_FORM_NODE_ARRAY`. */
  cfc_form_array_t *array;
} cfc_form_node_handle_u;

/**
 * @brief Tagged union representing a hierarchical form tree node.
 */
typedef struct cfc_form_node {
  /** @brief Active member discriminator. */
  cfc_form_node_type_e type;
  /** @brief Underlying node handle union. */
  cfc_form_node_handle_u as;
} cfc_form_node_t;

/**
 * @brief Optional configuration parameters for `cfc_form_control_create`.
 */
typedef struct cfc_form_control_config {
  /** @brief Optional custom allocator (NULL uses default CRT allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional isolated signal graph (NULL uses default global graph). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Optional UI-thread dispatcher used to marshal async validation
   * completions. */
  cfc_ui_dispatcher_t ui_dispatcher;
  /** @brief Optional custom value equality comparator. */
  cfc_equality_fn equality_fn;
  /** @brief Optional custom value destructor (for `CFC_SIGNAL_TYPE_POINTER`).
   */
  cfc_destructor_fn destructor_fn;
  /** @brief Initial validation debounce delay in milliseconds (`0` validates
   * immediately on every `set_value`). */
  uint32_t debounce_ms;
} cfc_form_control_config_t;

/**
 * @brief Wraps a non-NULL `cfc_form_control_t *` into a `cfc_form_node_t`.
 * @param ctrl Non-NULL form control handle.
 * @param out_node Non-NULL output receiving tagged form node.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_node_from_control(cfc_form_control_t *ctrl, cfc_form_node_t *out_node);

/**
 * @brief Wraps a non-NULL `cfc_form_group_t *` into a `cfc_form_node_t`.
 * @param group Non-NULL form group handle.
 * @param out_node Non-NULL output receiving tagged form node.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_node_from_group(cfc_form_group_t *group, cfc_form_node_t *out_node);

/**
 * @brief Wraps a non-NULL `cfc_form_array_t *` into a `cfc_form_node_t`.
 * @param array Non-NULL form array handle.
 * @param out_node Non-NULL output receiving tagged form node.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_node_from_array(cfc_form_array_t *array, cfc_form_node_t *out_node);

/**
 * @brief Creates a new reactive `cfc_form_control_t`.
 * @param initial_value Initial payload value (deep-copied for
 * `CFC_SIGNAL_TYPE_STRING` and stored for `cfc_form_control_reset`).
 * @param value_type Payload type discriminator.
 * @param config Optional configuration struct (NULL uses defaults).
 * @param out_ctrl Non-NULL output receiving created form control handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_create(
    cfc_signal_payload_u initial_value, cfc_signal_type_e value_type,
    const cfc_form_control_config_t *config, cfc_form_control_t **out_ctrl);

/**
 * @brief Destroys a `cfc_form_control_t`, unbinding any CVA callbacks and
 * releasing owned signals, validators, and strings, and sets `*ctrl = NULL`.
 * @param ctrl Non-NULL address of control pointer (`*ctrl` may be NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_destroy(cfc_form_control_t **ctrl);

/**
 * @brief Retrieves the payload type discriminator of `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param out_type Non-NULL output receiving `cfc_signal_type_e`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_value_type(
    const cfc_form_control_t *ctrl, cfc_signal_type_e *out_type);

/**
 * @brief Reads the current value payload of `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param out_value Non-NULL output receiving current `cfc_signal_payload_u`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_value(
    const cfc_form_control_t *ctrl, cfc_signal_payload_u *out_value);

/**
 * @brief Updates `ctrl`'s value, marks `ctrl` dirty, synchronizes any bound
 * `cfc_cva_t` view (with re-entrancy loop protection), and either validates
 * immediately (`debounce_ms == 0`) or arms keystroke debounce
 * (`CFC_FORM_PENDING`).
 * @param ctrl Non-NULL form control handle.
 * @param new_value New value payload.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or percolated
 * CVA/signal/validator error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_set_value(
    cfc_form_control_t *ctrl, cfc_signal_payload_u new_value);

/**
 * @brief Patches `ctrl`'s value (equivalent to `set_value` on leaf controls).
 * @param ctrl Non-NULL form control handle.
 * @param new_value New value payload.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_patch_value(
    cfc_form_control_t *ctrl, cfc_signal_payload_u new_value);

/**
 * @brief Resets `ctrl` back to its `initial_value`, clearing `dirty`,
 * `touched`, pending debounce/async tickets, and errors, updating any bound
 * CVA, and re-evaluating synchronous validity.
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_reset(cfc_form_control_t *ctrl);

/**
 * @brief Marks `ctrl` as touched (`touched = CFC_TRUE`).
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_mark_as_touched(cfc_form_control_t *ctrl);

/**
 * @brief Marks `ctrl` as pristine (`dirty = CFC_FALSE`).
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_mark_as_pristine(cfc_form_control_t *ctrl);

/**
 * @brief Disables `ctrl` (`status = CFC_FORM_DISABLED`), cancelling pending
 * validation and notifying any bound CVA (`set_disabled_state_fn`).
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or percolated CVA/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_disable(cfc_form_control_t *ctrl);

/**
 * @brief Re-enables `ctrl`, notifying any bound CVA and running validation.
 * @param ctrl Non-NULL form control handle.
 * @return `CFC_OK` on success, or percolated CVA/validator/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_enable(cfc_form_control_t *ctrl);

/**
 * @brief Sets or clears a manual error message on `ctrl` (non-empty `error_msg`
 * sets `CFC_FORM_INVALID`; `NULL` or `""` clears error and marks
 * `CFC_FORM_VALID` when enabled).
 * @param ctrl Non-NULL form control handle.
 * @param error_msg Error message string to copy, or NULL / `""` to clear.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_set_error(cfc_form_control_t *ctrl, const char *error_msg);

/**
 * @brief Retrieves the current error message on `ctrl` (NULL when valid).
 * @param ctrl Non-NULL form control handle.
 * @param out_error_msg Non-NULL output receiving borrowed `const char *` or
 * NULL.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_error(
    const cfc_form_control_t *ctrl, const char **out_error_msg);

/**
 * @brief Retrieves the current `cfc_form_status_e` of `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param out_status Non-NULL output receiving `cfc_form_status_e`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_status(
    const cfc_form_control_t *ctrl, cfc_form_status_e *out_status);

/**
 * @brief Retrieves whether `ctrl` has been touched (`CFC_TRUE` / `CFC_FALSE`).
 * @param ctrl Non-NULL form control handle.
 * @param out_touched Non-NULL output receiving touched flag.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_is_touched(
    const cfc_form_control_t *ctrl, cfc_bool_e *out_touched);

/**
 * @brief Retrieves whether `ctrl` has been dirtied (`CFC_TRUE` / `CFC_FALSE`).
 * @param ctrl Non-NULL form control handle.
 * @param out_dirty Non-NULL output receiving dirty flag.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_is_dirty(
    const cfc_form_control_t *ctrl, cfc_bool_e *out_dirty);

/**
 * @brief Appends a synchronous validator to `ctrl` and re-evaluates validity.
 * @param ctrl Non-NULL form control handle.
 * @param validator_fn Non-NULL synchronous validator callback.
 * @param userdata Opaque context forwarded to `validator_fn`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or validator
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_add_validator(
    cfc_form_control_t *ctrl, cfc_validator_fn validator_fn, void *userdata);

/**
 * @brief Configures (or clears with NULL) the asynchronous validator on `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param async_validator_fn Asynchronous validator callback (or NULL to clear).
 * @param userdata Opaque context forwarded to `async_validator_fn`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_set_async_validator(
    cfc_form_control_t *ctrl, cfc_async_validator_fn async_validator_fn,
    void *userdata);

/**
 * @brief Delivers the result of an asynchronous validation ticket (marshaled
 * through `ui_dispatcher` if configured). Stale tickets (`ticket_id !=
 * active_ticket`) are safely ignored with `CFC_OK`.
 * @param ctrl Non-NULL form control handle.
 * @param ticket_id Ticket identifier passed to `async_validator_fn`.
 * @param is_valid `CFC_TRUE` if valid, `CFC_FALSE` if invalid.
 * @param error_msg Optional error message when `is_valid == CFC_FALSE`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or dispatcher
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_complete_async_validation(cfc_form_control_t *ctrl,
                                           uint64_t ticket_id,
                                           cfc_bool_e is_valid,
                                           const char *error_msg);

/**
 * @brief Flushes any pending debounce timer and executes all synchronous (and
 * optional asynchronous) validators on `ctrl`.
 * @param ctrl Non-NULL form control handle.
 * @param out_status Optional output receiving resulting `cfc_form_status_e`
 * (may be NULL).
 * @return `CFC_OK` on successful validator execution (even when control status
 * is `CFC_FORM_INVALID`), or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_validate(
    cfc_form_control_t *ctrl, cfc_form_status_e *out_status);

/**
 * @brief Sets the keystroke validation debounce delay in milliseconds.
 * @param ctrl Non-NULL form control handle.
 * @param debounce_ms Debounce delay in milliseconds (`0` disables debounce).
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_set_debounce_ms(
    cfc_form_control_t *ctrl, uint32_t debounce_ms);

/**
 * @brief Gets the configured keystroke validation debounce delay in
 * milliseconds.
 * @param ctrl Non-NULL form control handle.
 * @param out_debounce_ms Non-NULL output receiving debounce delay in ms.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_debounce_ms(
    const cfc_form_control_t *ctrl, uint32_t *out_debounce_ms);

/**
 * @brief Advances `ctrl`'s pending debounce timer by `elapsed_ms` without OS
 * timer coupling, triggering `cfc_form_control_validate` once expired.
 * @param ctrl Non-NULL form control handle.
 * @param elapsed_ms Elapsed milliseconds since previous tick.
 * @return `CFC_OK` on success, or percolated validation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_tick(cfc_form_control_t *ctrl, uint32_t elapsed_ms);

/**
 * @brief Binds (or unbinds with NULL) a `cfc_cva_t` UI widget accessor to
 * `ctrl`, pushing `ctrl`'s current value & disabled state immediately and
 * registering re-entrancy-guarded `on_change` / `on_touched` listeners.
 * @param ctrl Non-NULL form control handle.
 * @param cva Optional Control Value Accessor descriptor (NULL unbinds).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or percolated CVA error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_control_bind_cva(cfc_form_control_t *ctrl, const cfc_cva_t *cva);

/**
 * @brief Retrieves `ctrl`'s reactive value signal.
 * @param ctrl Non-NULL form control handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED` when
 * built with `CFC_NO_SIGNALS`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_value_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `ctrl`'s reactive `CFC_SIGNAL_TYPE_INT32` status signal
 * (`cfc_form_status_e`).
 * @param ctrl Non-NULL form control handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_status_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `ctrl`'s reactive `CFC_SIGNAL_TYPE_BOOL` touched signal.
 * @param ctrl Non-NULL form control handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_touched_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `ctrl`'s reactive `CFC_SIGNAL_TYPE_BOOL` dirty signal.
 * @param ctrl Non-NULL form control handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_dirty_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `ctrl`'s reactive `CFC_SIGNAL_TYPE_STRING` error signal
 * (`""` when valid).
 * @param ctrl Non-NULL form control handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_control_get_error_signal(
    const cfc_form_control_t *ctrl, cfc_signal_t **out_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_CONTROL_H */
