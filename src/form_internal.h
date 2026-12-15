/**
 * @file form_internal.h
 * @brief Internal shared structures and parent-aggregation hooks across
 * `form_validators.c`, `form_control.c`, `form_group.c`, and `form_wizard.c`.
 */

#ifndef CFC_FORM_INTERNAL_H
#define CFC_FORM_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#ifndef CFC_NO_ROOM
#include "c_orm_meta.h"
#endif
#include "cfc/form_array.h"
#include "cfc/form_control.h"
#include "cfc/form_group.h"
#include "cfc/form_validators.h"
#include "cfc/form_wizard.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Internal parent status-change callback cascading status updates up
 * `FormControl` -> `FormGroup`/`FormArray` -> `Wizard` hierarchies.
 * @param parent_ctx Owning parent container or wizard pointer.
 * @return `CFC_OK` on success, or percolated signal propagation error.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_form_parent_notify_fn)(void *parent_ctx);

/**
 * @brief Registered synchronous validator entry on a `cfc_form_control_t`.
 */
typedef struct cfc_form_sync_validator_entry {
  /** @brief Validator callback pointer. */
  cfc_validator_fn fn;
  /** @brief Opaque user context forwarded to `fn`. */
  void *userdata;
} cfc_form_sync_validator_entry_t;

/**
 * @brief Concrete leaf `cfc_form_control_t` structure.
 */
struct cfc_form_control {
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or NULL). */
  const cfc_allocator_t *alloc;
  /** @brief Payload type discriminator. */
  cfc_signal_type_e value_type;
  /** @brief Owned clone of initial value used by `cfc_form_control_reset`. */
  cfc_signal_payload_u initial_value;
  /** @brief Current owned value payload. */
  cfc_signal_payload_u current_value;
  /** @brief Optional custom equality comparator. */
  cfc_equality_fn equality_fn;
  /** @brief Optional custom payload destructor (for `POINTER`). */
  cfc_destructor_fn destructor_fn;
  /** @brief Optional UI dispatcher for async completion marshaling. */
  cfc_ui_dispatcher_t ui_dispatcher;
  /** @brief Current validation/disabled status. */
  cfc_form_status_e status;
  /** @brief Touch state (`CFC_TRUE` after blur or `mark_as_touched`). */
  cfc_bool_e touched;
  /** @brief Dirty state (`CFC_TRUE` after edit or `set_value`). */
  cfc_bool_e dirty;
  /** @brief Owned heap copy of active error string (NULL when none). */
  char *error_msg;
  /** @brief Validation debounce delay in milliseconds (`0` = immediate). */
  uint32_t debounce_ms;
  /** @brief Remaining milliseconds on active debounce countdown (`0` = idle).
   */
  uint32_t debounce_remaining_ms;
  /** @brief `CFC_TRUE` while waiting for `cfc_form_control_tick` expiry. */
  cfc_bool_e debounce_pending;
  /** @brief Dynamic array of registered synchronous validators. */
  cfc_form_sync_validator_entry_t *validators;
  /** @brief Number of synchronous validators in `validators`. */
  size_t validator_count;
  /** @brief Allocated capacity of `validators`. */
  size_t validator_cap;
  /** @brief Optional registered asynchronous validator callback. */
  cfc_async_validator_fn async_validator_fn;
  /** @brief Opaque context forwarded to `async_validator_fn`. */
  void *async_userdata;
  /** @brief Monotonically increasing async validation ticket ID. */
  uint64_t active_ticket;
  /** @brief `CFC_TRUE` when a CVA descriptor is currently bound. */
  cfc_bool_e has_cva;
  /** @brief Copy of bound Control Value Accessor vtable. */
  cfc_cva_t cva;
  /** @brief Re-entrancy guard preventing infinite model<->CVA feedback loops.
   */
  cfc_bool_e in_cva_update;
  /** @brief Optional parent container (`FormGroup` / `FormArray`) notify hook.
   */
  cfc_form_parent_notify_fn parent_cb;
  /** @brief Opaque parent container pointer (`NULL` when unattached). */
  void *parent_ctx;
#ifndef CFC_NO_SIGNALS
  /** @brief Owned reactive value signal (`value_type`). */
  cfc_signal_t *value_signal;
  /** @brief Owned reactive status signal (`CFC_SIGNAL_TYPE_INT32`). */
  cfc_signal_t *status_signal;
  /** @brief Owned reactive touched signal (`CFC_SIGNAL_TYPE_BOOL`). */
  cfc_signal_t *touched_signal;
  /** @brief Owned reactive dirty signal (`CFC_SIGNAL_TYPE_BOOL`). */
  cfc_signal_t *dirty_signal;
  /** @brief Owned reactive error message signal (`CFC_SIGNAL_TYPE_STRING`). */
  cfc_signal_t *error_signal;
#endif
};

/**
 * @brief Named child entry inside `cfc_form_group_t`.
 */
typedef struct cfc_form_group_entry {
  /** @brief Owned heap copy of field key name. */
  char *name;
  /** @brief Tagged child node (`CONTROL`, `GROUP`, or `ARRAY`). */
  cfc_form_node_t node;
} cfc_form_group_entry_t;

/**
 * @brief Concrete keyed `cfc_form_group_t` structure.
 */
struct cfc_form_group {
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or NULL). */
  const cfc_allocator_t *alloc;
  /** @brief Destroy attached child nodes automatically on group destroy/remove.
   */
  cfc_bool_e owns_children;
  /** @brief Dynamic array of named child entries. */
  cfc_form_group_entry_t *entries;
  /** @brief Number of named child entries. */
  size_t count;
  /** @brief Allocated capacity of `entries`. */
  size_t cap;
  /** @brief Current aggregated `cfc_form_status_e`. */
  cfc_form_status_e status;
  /** @brief Optional parent container or `cfc_wizard_t` notification hook. */
  cfc_form_parent_notify_fn parent_cb;
  /** @brief Opaque parent container or `cfc_wizard_t` pointer. */
  void *parent_ctx;
#ifndef CFC_NO_SIGNALS
  /** @brief Owned reactive `INT32` status signal. */
  cfc_signal_t *status_signal;
  /** @brief Owned reactive `BOOL` validity signal (`status == CFC_FORM_VALID`).
   */
  cfc_signal_t *is_valid_signal;
#endif
};

/**
 * @brief Concrete indexed `cfc_form_array_t` structure.
 */
struct cfc_form_array {
  /** @brief Copy of custom allocator vtable when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or NULL). */
  const cfc_allocator_t *alloc;
  /** @brief Destroy attached child nodes automatically on array destroy/remove.
   */
  cfc_bool_e owns_children;
  /** @brief Dynamic array of ordered child `cfc_form_node_t` items. */
  cfc_form_node_t *items;
  /** @brief Number of child nodes in `items`. */
  size_t count;
  /** @brief Allocated capacity of `items`. */
  size_t cap;
  /** @brief Current aggregated `cfc_form_status_e`. */
  cfc_form_status_e status;
  /** @brief Optional parent container notification hook. */
  cfc_form_parent_notify_fn parent_cb;
  /** @brief Opaque parent container pointer. */
  void *parent_ctx;
#ifndef CFC_NO_SIGNALS
  /** @brief Owned reactive `INT32` status signal. */
  cfc_signal_t *status_signal;
#endif
};

/**
 * @brief Preserves earliest error across sequential form teardown calls.
 * @param next_err Error returned by latest cleanup operation.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise `next_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err);

/**
 * @brief Frees `*ptr` via `alloc`, zeroes `*ptr`, and preserves `prev_err`.
 * @param alloc Optional custom allocator.
 * @param ptr Non-NULL address of heap pointer to free.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err);

#ifndef CFC_NO_SIGNALS
/**
 * @brief Sets an `INT32` signal while accumulating earliest error.
 * @param sig Non-NULL `INT32` signal handle.
 * @param val Target integer value.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_sig_i32_acc_destroy(cfc_signal_t *sig,
                                                        int32_t val,
                                                        cfc_error_e prev_err);

/**
 * @brief Sets a `BOOL` signal while accumulating earliest error.
 * @param sig Non-NULL `BOOL` signal handle.
 * @param val Target boolean value.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_sig_bool_acc_destroy(cfc_signal_t *sig,
                                                         cfc_bool_e val,
                                                         cfc_error_e prev_err);

/**
 * @brief Sets a `STRING` signal while accumulating earliest error.
 * @param sig Non-NULL `STRING` signal handle.
 * @param val Target NUL-terminated string.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_sig_str_acc_destroy(cfc_signal_t *sig,
                                                        const char *val,
                                                        cfc_error_e prev_err);
#endif

/**
 * @brief Parses a base-10 signed 64-bit integer from `str` without trailing
 * characters, setting `*out_ok` to `CFC_TRUE` on valid syntax/range.
 * @param str Non-NULL string to parse.
 * @param out_val Non-NULL output receiving parsed `int64_t`.
 * @param out_ok Non-NULL output receiving `CFC_TRUE` on valid integer.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_parse_i64_destroy(const char *str,
                                                      int64_t *out_val,
                                                      cfc_bool_e *out_ok);

/**
 * @brief Parses an IEEE-754 `double` from `str` without trailing characters,
 * setting `*out_ok` to `CFC_TRUE` on valid syntax/range.
 * @param str Non-NULL string to parse.
 * @param out_val Non-NULL output receiving parsed `double`.
 * @param out_ok Non-NULL output receiving `CFC_TRUE` on valid number.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_parse_f64_destroy(const char *str,
                                                      double *out_val,
                                                      cfc_bool_e *out_ok);

#ifndef CFC_NO_ROOM
/**
 * @brief Populates a single `c_orm_column_meta_t` field inside `entity_buf`
 * from `ctrl` and `value`, enforcing column nullability, fixed length, and
 * scalar parse constraints.
 * @param ctrl Non-NULL form control handle.
 * @param value Candidate value payload.
 * @param col Non-NULL target `c-orm` column metadata.
 * @param entity_buf Non-NULL zeroed entity struct buffer.
 * @param out_col_valid Non-NULL output receiving `CFC_TRUE` if constraints
 * passed.
 * @param out_msg Non-NULL output receiving static failure message when invalid.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_orm_populate_col_destroy(
    const cfc_form_control_t *ctrl, cfc_signal_payload_u value,
    const c_orm_column_meta_t *col, void *entity_buf, cfc_bool_e *out_col_valid,
    const char **out_msg);

/**
 * @brief Runs `c_orm_validate(meta, entity_buf)` and writes `CFC_TRUE` to
 * `*out_ok` on `C_ORM_OK`.
 * @param meta Non-NULL `c-orm` table metadata.
 * @param entity_buf Non-NULL populated entity buffer.
 * @param out_ok Non-NULL output receiving `CFC_TRUE` when schema-valid.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_form_orm_check_valid_destroy(
    const c_orm_table_meta_t *meta, const void *entity_buf, cfc_bool_e *out_ok);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_INTERNAL_H */
