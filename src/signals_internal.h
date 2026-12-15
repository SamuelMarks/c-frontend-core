/**
 * @file signals_internal.h
 * @brief Internal cross-subsystem helpers for reactive signal ownership
 * handoff.
 */

#ifndef CFC_SIGNALS_INTERNAL_H
#define CFC_SIGNALS_INTERNAL_H

/* clang-format off */
#include "cfc/signals.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifndef CFC_NO_SIGNALS

#ifdef CFC_TESTING
/** @brief Exports internal signal helpers in test builds for white-box tests.
 */
#define CFC_SIGNALS_INTERNAL_API CFC_EXPORT
#else
/** @brief Keeps internal signal helpers hidden in production shared builds. */
#define CFC_SIGNALS_INTERNAL_API
#endif

/**
 * @brief Updates `sig` with `new_val` and reports whether `sig` adopted (or
 * already holds) ownership of `new_val`.
 *
 * Used by internal subsystems (`room_dao`, `data_source`) that allocate heap
 * objects managed by `sig->destructor_fn` so pre-adoption errors (such as graph
 * mutex lock failure) allow the caller to destroy `new_val` without risking a
 * double-free on post-adoption propagation failures.
 *
 * @param sig Non-NULL target signal handle.
 * @param new_val New payload value.
 * @param out_adopted Non-NULL output set to `CFC_TRUE` if `sig->value` now owns
 * (or already pointed to) `new_val`, or `CFC_FALSE` if `sig` never adopted it.
 * @return `CFC_OK` on success, or percolated lock/clone/destructor/DAG error.
 */
CFC_SIGNALS_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_signal_set_adopt(
    cfc_signal_t *sig, cfc_signal_payload_u new_val, cfc_bool_e *out_adopted);

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_SIGNALS_INTERNAL_H */
