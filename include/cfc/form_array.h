/**
 * @file form_array.h
 * @brief Dynamic indexed `cfc_form_array_t` aggregating status, validation,
 * touch, and reset operations across ordered child `cfc_form_node_t`s.
 */

#ifndef CFC_FORM_ARRAY_H
#define CFC_FORM_ARRAY_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/form_control.h"
#include "cfc/form_group.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Creates a new dynamic indexed `cfc_form_array_t`.
 * @param config Optional container configuration (NULL uses defaults).
 * @param out_array Non-NULL output receiving created form array handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_create(
    const cfc_form_container_config_t *config, cfc_form_array_t **out_array);

/**
 * @brief Destroys a `cfc_form_array_t` (destroying children if `owns_children`
 * was enabled) and sets `*array = NULL`.
 * @param array Non-NULL address of form array pointer (`*array` may be NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_destroy(cfc_form_array_t **array);

/**
 * @brief Appends `node` to the end of `array`, rejecting ancestor cycles
 * (`CFC_ERR_CYCLE`).
 * @param array Non-NULL form array handle.
 * @param node Tagged child node to append.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_CYCLE`, or
 * `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_push(cfc_form_array_t *array, cfc_form_node_t node);

/**
 * @brief Inserts `node` into `array` at `index` (`0 <= index <= count`).
 * @param array Non-NULL form array handle.
 * @param index Target 0-based insertion index.
 * @param node Tagged child node to insert.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `index > count`,
 * `CFC_ERR_CYCLE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_insert_at(
    cfc_form_array_t *array, size_t index, cfc_form_node_t node);

/**
 * @brief Removes the child node at `index` from `array` (destroying it if
 * `owns_children == CFC_TRUE`).
 * @param array Non-NULL form array handle.
 * @param index Target 0-based element index (`< count`).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOT_FOUND` if
 * `index >= count`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_remove_at(cfc_form_array_t *array, size_t index);

/**
 * @brief Removes all child nodes from `array` (destroying them if
 * `owns_children == CFC_TRUE`).
 * @param array Non-NULL form array handle.
 * @return `CFC_OK` on success, or percolated teardown/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_clear(cfc_form_array_t *array);

/**
 * @brief Retrieves the child `cfc_form_node_t` at `index`.
 * @param array Non-NULL form array handle.
 * @param index Target 0-based element index.
 * @param out_node Non-NULL output receiving `cfc_form_node_t`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOT_FOUND`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_get_node(
    const cfc_form_array_t *array, size_t index, cfc_form_node_t *out_node);

/**
 * @brief Retrieves the number of child nodes currently in `array`.
 * @param array Non-NULL form array handle.
 * @param out_count Non-NULL output receiving element count.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_count(const cfc_form_array_t *array, size_t *out_count);

/**
 * @brief Retrieves the aggregated `cfc_form_status_e` across all child nodes in
 * `array`.
 * @param array Non-NULL form array handle.
 * @param out_status Non-NULL output receiving `cfc_form_status_e`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_get_status(
    const cfc_form_array_t *array, cfc_form_status_e *out_status);

/**
 * @brief Recursively flushes debounce timers and runs validators across all
 * child nodes in `array`.
 * @param array Non-NULL form array handle.
 * @param out_status Optional output receiving aggregated `cfc_form_status_e`.
 * @return `CFC_OK` on success, or percolated validation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_validate_all(
    cfc_form_array_t *array, cfc_form_status_e *out_status);

/**
 * @brief Recursively marks every leaf control inside `array` as touched.
 * @param array Non-NULL form array handle.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_mark_all_as_touched(cfc_form_array_t *array);

/**
 * @brief Recursively resets every leaf control inside `array` to its initial
 * value and pristine/untouched state.
 * @param array Non-NULL form array handle.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_array_reset(cfc_form_array_t *array);

/**
 * @brief Retrieves `array`'s reactive `CFC_SIGNAL_TYPE_INT32` aggregated status
 * signal (`cfc_form_status_e`).
 * @param array Non-NULL form array handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_array_get_status_signal(
    const cfc_form_array_t *array, cfc_signal_t **out_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_ARRAY_H */
