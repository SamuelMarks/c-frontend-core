/**
 * @file form_wizard.h
 * @brief Multi-step validated form wizard (`cfc_wizard_t`) gating forward page
 * transitions on `cfc_form_group_t` validity and exposing reactive step
 * navigation signals.
 */

#ifndef CFC_FORM_WIZARD_H
#define CFC_FORM_WIZARD_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/form_group.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Optional configuration parameters for `cfc_wizard_create`.
 */
typedef struct cfc_wizard_config {
  /** @brief Optional custom allocator (NULL uses default CRT allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional isolated signal graph (NULL uses default global graph). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Destroy attached page `cfc_form_group_t`s automatically when the
   * wizard is destroyed. */
  cfc_bool_e owns_groups;
} cfc_wizard_config_t;

/**
 * @brief Creates a new multi-step form wizard.
 * @param config Optional wizard configuration (NULL uses defaults).
 * @param out_wizard Non-NULL output receiving created wizard handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_wizard_create(const cfc_wizard_config_t *config, cfc_wizard_t **out_wizard);

/**
 * @brief Destroys a `cfc_wizard_t` (destroying page groups if `owns_groups` was
 * enabled) and sets `*wizard = NULL`.
 * @param wizard Non-NULL address of wizard pointer (`*wizard` may be NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_destroy(cfc_wizard_t **wizard);

/**
 * @brief Appends a step page (`page_id`, `form_group`) to `wizard`.
 * @param wizard Non-NULL wizard handle.
 * @param page_id Non-NULL, non-empty unique step identifier string.
 * @param form_group Non-NULL form group validating this step.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_CONFLICT` on duplicate
 * `page_id` or already-attached `form_group`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_add_page(
    cfc_wizard_t *wizard, const char *page_id, cfc_form_group_t *form_group);

/**
 * @brief Retrieves the number of pages registered in `wizard`.
 * @param wizard Non-NULL wizard handle.
 * @param out_count Non-NULL output receiving page count.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_wizard_get_page_count(const cfc_wizard_t *wizard, size_t *out_count);

/**
 * @brief Retrieves the 0-based index, `page_id`, and `cfc_form_group_t *` of
 * `wizard`'s currently active page.
 * @param wizard Non-NULL wizard handle.
 * @param out_index Optional output receiving 0-based active index (may be
 * NULL).
 * @param out_page_id Optional output receiving borrowed active `page_id` (may
 * be NULL).
 * @param out_group Optional output receiving active `cfc_form_group_t *` (may
 * be NULL).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `wizard` is NULL, or
 * `CFC_ERR_NOT_FOUND` if `wizard` has 0 pages.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_get_current_page(
    const cfc_wizard_t *wizard, size_t *out_index, const char **out_page_id,
    cfc_form_group_t **out_group);

/**
 * @brief Retrieveswhether `wizard` has completed its final step (`CFC_TRUE`
 * after `cfc_wizard_next` succeeds on the last page).
 * @param wizard Non-NULL wizard handle.
 * @param out_complete Non-NULL output receiving completion flag.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_wizard_is_complete(const cfc_wizard_t *wizard, cfc_bool_e *out_complete);

/**
 * @brief Validates the current page's `cfc_form_group_t`: on failure, marks all
 * controls on the current page touched and returns `CFC_ERR_VALIDATION`; when
 * `CFC_FORM_VALID` (or `CFC_FORM_DISABLED`), advances to the next page (or
 * marks `is_complete = CFC_TRUE` on the final page).
 * @param wizard Non-NULL wizard handle.
 * @return `CFC_OK` on advance/completion, `CFC_ERR_EMPTY_STACK` if 0 pages,
 * `CFC_ERR_VALIDATION` if current page is invalid/pending, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_next(cfc_wizard_t *wizard);

/**
 * @brief Moves `wizard` back one step (`current_index - 1`) and clears
 * `is_complete`.
 * @param wizard Non-NULL wizard handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `wizard` is NULL, or
 * `CFC_ERR_EMPTY_STACK` if 0 pages or already at index `0`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_prev(cfc_wizard_t *wizard);

/**
 * @brief Navigates `wizard` to `target_index`, validating every intermediate
 * step (`current_index .. target_index - 1`) when moving forward (stopping at
 * and marking touched the first invalid step with `CFC_ERR_VALIDATION`).
 * @param wizard Non-NULL wizard handle.
 * @param target_index Target 0-based page index (`< page_count`).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOT_FOUND` if
 * `target_index >= page_count`, or `CFC_ERR_VALIDATION`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_wizard_go_to_index(cfc_wizard_t *wizard, size_t target_index);

/**
 * @brief Resets all registered page `cfc_form_group_t`s, rewinds
 * `current_index` to `0`, and clears `is_complete`.
 * @param wizard Non-NULL wizard handle.
 * @return `CFC_OK` on success, or percolated reset/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_reset(cfc_wizard_t *wizard);

/**
 * @brief Retrieves `wizard`'s reactive `CFC_SIGNAL_TYPE_INT32` current page
 * index signal.
 * @param wizard Non-NULL wizard handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_get_current_index_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `wizard`'s reactive `CFC_SIGNAL_TYPE_BOOL` `can_next` signal
 * (`CFC_TRUE` when active page is valid/disabled and wizard is not yet
 * complete).
 * @param wizard Non-NULL wizard handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_get_can_next_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `wizard`'s reactive `CFC_SIGNAL_TYPE_BOOL` `can_prev` signal
 * (`CFC_TRUE` when `page_count > 0 && current_index > 0`).
 * @param wizard Non-NULL wizard handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_get_can_prev_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal);

/**
 * @brief Retrieves `wizard`'s reactive `CFC_SIGNAL_TYPE_BOOL` completion
 * signal.
 * @param wizard Non-NULL wizard handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_wizard_get_is_complete_signal(
    const cfc_wizard_t *wizard, cfc_signal_t **out_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_FORM_WIZARD_H */
