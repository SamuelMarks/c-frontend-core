/**
 * @file test_forms_common.h
 * @brief Shared CVA widget fakes, async validator harnesses, and ORM metadata
 * fixtures for `test_forms.c` and `test_forms_faults.c`.
 */

#ifndef CFC_TEST_FORMS_COMMON_H
#define CFC_TEST_FORMS_COMMON_H

/* clang-format off */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CFC_NO_ROOM
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#endif
#include "cfc/cfc.h"
#include "../src/form_internal.h"
#include "greatest.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifndef CFC_NO_SIGNALS

/** @brief Simulated UI widget for ControlValueAccessor (CVA) bridge tests. */
typedef struct mock_cva_widget {
  /** @brief Widget text buffer. */
  char text[128];
  /** @brief Disabled state flag. */
  cfc_bool_e is_disabled;
  /** @brief Registered CVA change callback. */
  cfc_cva_change_cb on_change;
  /** @brief Registered CVA change callback userdata. */
  void *change_ud;
  /** @brief Registered CVA touch callback. */
  cfc_cva_touch_cb on_touch;
  /** @brief Registered CVA touch callback userdata. */
  void *touch_ud;
  /** @brief Number of `write_value` calls. */
  int write_count;
  /** @brief Whether `write_value` echoes `on_change` synchronously. */
  cfc_bool_e echo_back_on_write;
  /** @brief Optional injected error for `write_value`. */
  cfc_error_e write_err;
  /** @brief Optional injected error for `register_on_change`. */
  cfc_error_e reg_change_err;
  /** @brief Optional injected error for `register_on_touched`. */
  cfc_error_e reg_touch_err;
  /** @brief Optional injected error for `set_disabled_state`. */
  cfc_error_e disable_err;
} mock_cva_widget_t;

/** @brief Async validator tracking context. */
typedef struct async_val_ctx {
  /** @brief Most recent ticket ID issued. */
  uint64_t last_ticket;
  /** @brief Number of async validator invocations. */
  int calls;
  /** @brief Optional injected startup error. */
  cfc_error_e start_err;
} async_val_ctx_t;

/** @brief Mock UI thread dispatch queue for marshaled form callbacks. */
typedef struct mock_ui_queue {
  /** @brief Queued task function pointer. */
  cfc_dispatch_task_fn fn;
  /** @brief Queued task argument. */
  void *arg;
  /** @brief Optional injected post error. */
  cfc_error_e post_err;
  /** @brief Number of tasks posted. */
  int posted;
} mock_ui_queue_t;

/** @brief Global counter tracking pointer payload destructor calls. */
extern int g_ptr_dtor_count;

/**
 * @brief Mock CVA `write_value` callback.
 * @param widget Pointer to `mock_cva_widget_t`.
 * @param value Value payload written to widget.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_cva_write(void *widget,
                                          cfc_signal_payload_u value);

/**
 * @brief Mock CVA `register_on_change` callback.
 * @param widget Pointer to `mock_cva_widget_t`.
 * @param cb CVA change callback.
 * @param userdata CVA userdata.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_cva_reg_change(void *widget,
                                               cfc_cva_change_cb cb,
                                               void *userdata);

/**
 * @brief Mock CVA `register_on_touched` callback.
 * @param widget Pointer to `mock_cva_widget_t`.
 * @param cb CVA touch callback.
 * @param userdata CVA userdata.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_cva_reg_touch(void *widget, cfc_cva_touch_cb cb,
                                              void *userdata);

/**
 * @brief Mock CVA `set_disabled_state` callback.
 * @param widget Pointer to `mock_cva_widget_t`.
 * @param is_disabled Disabled boolean state.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_cva_set_disabled(void *widget,
                                                 cfc_bool_e is_disabled);

/**
 * @brief Mock async validator callback recording ticket IDs.
 * @param ctrl Form control under validation.
 * @param value Candidate value payload.
 * @param ticket_id Monotonic validation ticket ID.
 * @param userdata Pointer to `async_val_ctx_t`.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_async_validator(cfc_form_control_t *ctrl,
                                                cfc_signal_payload_u value,
                                                uint64_t ticket_id,
                                                void *userdata);

/**
 * @brief Mock UI dispatcher callback queuing task onto `mock_ui_queue_t`.
 * @param task_fn Task callback.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to `mock_ui_queue_t`.
 * @return `CFC_OK` or injected error.
 */
CFC_NO_DISCARD cfc_error_e mock_post_to_ui(cfc_dispatch_task_fn task_fn,
                                           void *task_arg, void *ui_ctx);

/**
 * @brief Custom pointer payload destructor freeing `val.ptr_val`.
 * @param val Released payload.
 * @return `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e test_ptr_dtor(cfc_signal_payload_u val);

#ifndef CFC_NO_ROOM
/** @brief Referenced company entity for ORM `BELONGS_TO` validation tests. */
typedef struct orm_company {
  /** @brief Primary key ID. */
  int32_t id;
} orm_company_t;

/** @brief Employee form struct mapped to `c_orm_table_meta_t`. */
typedef struct orm_employee_form {
  /** @brief Primary key ID. */
  int32_t id;
  /** @brief Foreign key to `companies.id`. */
  int32_t company_id;
  /** @brief Required employee name. */
  char *name;
  /** @brief Fixed-length code buffer. */
  char code[6];
  /** @brief Precision-bounded string code pointer. */
  char *fixed_ptr_code;
  /** @brief 64-bit salary field. */
  int64_t salary;
  /** @brief 32-bit float rating field. */
  float rating;
  /** @brief 64-bit double bonus field. */
  double bonus;
  /** @brief Active boolean flag. */
  bool active;
  /** @brief Lazy `BELONGS_TO` relation container. */
  struct {
    /** @brief Lazy relation context pointer. */
    void *lazy_ctx;
    /** @brief Loaded company pointer. */
    orm_company_t *data;
  } company;
} orm_employee_form_t;

/** @brief Shared employee ORM relation metadata array. */
extern c_orm_relation_meta_t g_emp_rels[1];
/** @brief Shared employee ORM column metadata array. */
extern c_orm_column_meta_t g_emp_cols[10];
/** @brief Shared employee ORM table metadata descriptor. */
extern c_orm_table_meta_t g_emp_meta;

/**
 * @brief Initializes `g_emp_rels`, `g_emp_cols`, and `g_emp_meta`.
 * @return `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e init_emp_orm_meta(void);
#endif /* !CFC_NO_ROOM */

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_FORMS_COMMON_H */
