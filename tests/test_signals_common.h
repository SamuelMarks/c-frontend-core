/**
 * @file test_signals_common.h
 * @brief Shared fixtures, callbacks, and fault-injection allocators for
 * `test_signals.c` and `test_signals_faults.c`.
 */

#ifndef CFC_TEST_SIGNALS_COMMON_H
#define CFC_TEST_SIGNALS_COMMON_H

/* clang-format off */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "cfc/cfc.h"
#include "../src/signals_internal.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Programmable test allocator tracking calls and injecting failures.
 */
typedef struct sig_test_alloc_ctx {
  /** @brief Number of malloc calls. */
  int malloc_calls;
  /** @brief Number of realloc calls. */
  int realloc_calls;
  /** @brief Number of free calls. */
  int free_calls;
  /** @brief 1-based malloc call index to fail (0 = disabled). */
  int fail_malloc_at;
  /** @brief 1-based realloc call index to fail (0 = disabled). */
  int fail_realloc_at;
  /** @brief 1-based free call index to fail (0 = disabled). */
  int fail_free_at;
} sig_test_alloc_ctx_t;

/**
 * @brief Diamond DAG fixture: A -> B (A*2), A -> C (A+10), B & C -> D (B+C),
 * plus an effect observing D to verify zero intermediate glitches.
 */
typedef struct diamond_ctx {
  /** @brief Root signal A. */
  cfc_signal_t *sig_a;
  /** @brief Derived B = A * 2. */
  cfc_computed_t *comp_b;
  /** @brief Derived C = A + 10. */
  cfc_computed_t *comp_c;
  /** @brief Derived D = B + C. */
  cfc_computed_t *comp_d;
  /** @brief Number of times D evaluated. */
  int d_evals;
  /** @brief Number of times effect ran. */
  int effect_runs;
  /** @brief Number of times effect cleanup ran. */
  int cleanup_runs;
  /** @brief Last value observed by effect. */
  int32_t last_effect_val;
  /** @brief Optional injected error code for cleanup callback. */
  cfc_error_e fail_cleanup_rc;
  /** @brief Optional injected error code for effect callback. */
  cfc_error_e fail_effect_rc;
} diamond_ctx_t;

/** @brief Global counter for custom equality/destructor tests. */
extern int g_custom_dtor_calls;
/** @brief Optional failure error code for custom destructor tests. */
extern cfc_error_e g_custom_dtor_fail_rc;

/**
 * @brief Programmable test malloc callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e sig_test_malloc_cb(void *ctx, size_t size,
                                              void **out_ptr);

/**
 * @brief Programmable test realloc callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param ptr Existing pointer.
 * @param new_size New byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e sig_test_realloc_cb(void *ctx, void *ptr,
                                               size_t new_size, void **out_ptr);

/**
 * @brief Programmable test free callback.
 * @param ctx Pointer to sig_test_alloc_ctx_t.
 * @param ptr Pointer to free.
 * @return CFC_OK or CFC_ERR_IO.
 */
CFC_NO_DISCARD cfc_error_e sig_test_free_cb(void *ctx, void *ptr);

/**
 * @brief Computes B = A * 2.
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e compute_diamond_b(void *userdata, int32_t *out_val);

/**
 * @brief Computes D = B + C (reads B twice to exercise duplicate-edge skip).
 * @param userdata Pointer to diamond_ctx_t.
 * @param out_val Output int32.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e compute_diamond_d(void *userdata, int32_t *out_val);

/**
 * @brief Effect observing D.
 * @param userdata Pointer to diamond_ctx_t.
 * @return CFC_OK or injected error.
 */
CFC_NO_DISCARD cfc_error_e diamond_effect_cb(void *userdata);

/**
 * @brief Cleanup callback for diamond effect.
 * @param userdata Pointer to diamond_ctx_t.
 * @return CFC_OK or injected error.
 */
CFC_NO_DISCARD cfc_error_e diamond_cleanup_cb(void *userdata);

/**
 * @brief Custom destructor counting calls and optionally failing.
 * @param val Released payload.
 * @return CFC_OK or g_custom_dtor_fail_rc.
 */
CFC_NO_DISCARD cfc_error_e custom_dtor_cb(cfc_signal_payload_u val);

/**
 * @brief Functional update callback adding *(int32_t *)userdata.
 * @param current_val Current payload.
 * @param userdata Pointer to int32_t delta (NULL triggers simulated error).
 * @param out_new_val Output payload.
 * @return CFC_OK or CFC_ERR_VALIDATION.
 */
CFC_NO_DISCARD cfc_error_e
add_delta_update_cb(cfc_signal_payload_u current_val, void *userdata,
                    cfc_signal_payload_u *out_new_val);

/**
 * @brief Typed string computed callback returning greeting or NULL.
 * @param userdata Pointer to string signal (or NULL to fail).
 * @param out_val Output borrowed string pointer.
 * @return CFC_OK or CFC_ERR_PARSE.
 */
CFC_NO_DISCARD cfc_error_e compute_greeting_str_cb(void *userdata,
                                                   const char **out_val);

/**
 * @brief Generic int32 computed callback returning i32_val * 2.
 * @param userdata Pointer to int32 signal.
 * @param out_val Output payload.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e
compute_generic_i32_cb(void *userdata, cfc_signal_payload_u *out_val);

/**
 * @brief Generic string computed callback returning str_val payload.
 * @param userdata Pointer to string signal.
 * @param out_val Output payload.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e
compute_generic_str_cb(void *userdata, cfc_signal_payload_u *out_val);

/**
 * @brief Typed bool computed callback checking positive int32 signal.
 * @param userdata Pointer to int32 signal.
 * @param out_val Output boolean.
 * @return CFC_OK or error.
 */
CFC_NO_DISCARD cfc_error_e compute_is_positive_bool_cb(void *userdata,
                                                       cfc_bool_e *out_val);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_SIGNALS_COMMON_H */
