/**
 * @file form_group.h
 * @brief Hierarchical keyed `cfc_form_group_t` aggregating status, validation,
 * touch/reset propagation, and `c_orm_validate` struct-level validation.
 */

#ifndef CFC_FORM_GROUP_H
#define CFC_FORM_GROUP_H

/* clang-format off */
#include <stddef.h>
#ifndef CFC_NO_ROOM
#include "c_orm_meta.h"
#endif
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/form_control.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Optional configuration parameters for `cfc_form_group_create` and
 * `cfc_form_array_create`.
 */
typedef struct cfc_form_container_config {
  /** @brief Optional custom allocator (NULL uses default CRT allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional isolated signal graph (NULL uses default global graph). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Destroy child controls/groups/arrays automatically when this
   * container is destroyed (`CFC_FALSE` leaves ownership with caller). */
  cfc_bool_e owns_children;
} cfc_form_container_config_t;

/**
 * @brief Creates a new keyed `cfc_form_group_t`.
 * @param config Optional container configuration (NULL uses defaults).
 * @param out_group Non-NULL output receiving created form group handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_create(
    const cfc_form_container_config_t *config, cfc_form_group_t **out_group);

/**
 * @brief Destroys a `cfc_form_group_t` (destroying children if `owns_children`
 * was enabled) and sets `*group = NULL`.
 * @param group Non-NULL address of form group pointer (`*group` may be NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_destroy(cfc_form_group_t **group);

/**
 * @brief Adds a named `cfc_form_node_t` (`CONTROL`, `GROUP`, or `ARRAY`) to
 * `group`, rejecting duplicate keys or ancestor cycles (`CFC_ERR_CYCLE`).
 * @param group Non-NULL form group handle.
 * @param name Non-NULL, non-empty field key name.
 * @param node Tagged child node to attach.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_CONFLICT` on duplicate
 * key, `CFC_ERR_CYCLE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_add_node(
    cfc_form_group_t *group, const char *name, cfc_form_node_t node);

/**
 * @brief Convenience helper adding a named leaf `cfc_form_control_t *` to
 * `group`.
 * @param group Non-NULL form group handle.
 * @param name Non-NULL, non-empty field key name.
 * @param ctrl Non-NULL leaf form control handle.
 * @return `CFC_OK` on success, or percolated `add_node` error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_add_control(
    cfc_form_group_t *group, const char *name, cfc_form_control_t *ctrl);

/**
 * @brief Removes a named child node from `group` (destroying it if
 * `owns_children == CFC_TRUE`).
 * @param group Non-NULL form group handle.
 * @param name Non-NULL field key name to remove.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOT_FOUND`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_remove(cfc_form_group_t *group, const char *name);

/**
 * @brief Looks up a named child `cfc_form_node_t` in `group`.
 * @param group Non-NULL form group handle.
 * @param name Non-NULL field key name.
 * @param out_node Non-NULL output receiving `cfc_form_node_t`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOT_FOUND`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_get_node(
    const cfc_form_group_t *group, const char *name, cfc_form_node_t *out_node);

/**
 * @brief Looks up a named leaf `cfc_form_control_t *` in `group`.
 * @param group Non-NULL form group handle.
 * @param name Non-NULL field key name.
 * @param out_ctrl Non-NULL output receiving `cfc_form_control_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` (including if `name` refers to a
 * nested group/array rather than a leaf control), or `CFC_ERR_NOT_FOUND`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_get_control(const cfc_form_group_t *group, const char *name,
                           cfc_form_control_t **out_ctrl);

/**
 * @brief Retrieves the aggregated `cfc_form_status_e` across all child nodes in
 * `group`.
 * @param group Non-NULL form group handle.
 * @param out_status Non-NULL output receiving `cfc_form_status_e`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_get_status(
    const cfc_form_group_t *group, cfc_form_status_e *out_status);

/**
 * @brief Checks whether `group`'s aggregated status is `CFC_FORM_VALID`.
 * @param group Non-NULL form group handle.
 * @param out_valid Non-NULL output receiving `CFC_TRUE` or `CFC_FALSE`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_is_valid(const cfc_form_group_t *group, cfc_bool_e *out_valid);

/**
 * @brief Recursively flushes debounce timers and runs validators across all
 * child nodes in `group`.
 * @param group Non-NULL form group handle.
 * @param out_status Optional output receiving aggregated `cfc_form_status_e`.
 * @return `CFC_OK` on success, or percolated validation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_validate_all(
    cfc_form_group_t *group, cfc_form_status_e *out_status);

/**
 * @brief Recursively marks every leaf control inside `group` as touched.
 * @param group Non-NULL form group handle.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_mark_all_as_touched(cfc_form_group_t *group);

/**
 * @brief Recursively resets every leaf control inside `group` to its initial
 * value and pristine/untouched state.
 * @param group Non-NULL form group handle.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_form_group_reset(cfc_form_group_t *group);

/**
 * @brief Retrieves `group`'s reactive `CFC_SIGNAL_TYPE_INT32` aggregated status
 * signal (`cfc_form_status_e`).
 * @param group Non-NULL form group handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_get_status_signal(
    const cfc_form_group_t *group, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `group`'s reactive `CFC_SIGNAL_TYPE_BOOL` validity signal
 * (`CFC_TRUE` iff status is `CFC_FORM_VALID`).
 * @param group Non-NULL form group handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_get_is_valid_signal(
    const cfc_form_group_t *group, cfc_signal_t **out_signal);

#ifndef CFC_NO_ROOM
/**
 * @brief Hydrates a temporary entity struct (`out_entity` if provided, or an
 * internal buffer) from `group`'s controls matching `meta->columns`, validates
 * every column plus `c_orm_validate(meta, entity)`, and sets field errors on
 * violating controls!
 * @param group Non-NULL form group handle.
 * @param meta Non-NULL `c-orm` table metadata descriptor.
 * @param out_valid Non-NULL output receiving `CFC_TRUE` if all controls and
 * `c_orm_validate` succeeded.
 * @return `CFC_OK` on completed validation check, `CFC_ERR_INVAL`, or
 * `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_form_group_validate_orm_meta(
    cfc_form_group_t *group, const c_orm_table_meta_t *meta,
    cfc_bool_e *out_valid);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_GROUP_H */
