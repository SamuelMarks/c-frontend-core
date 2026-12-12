/**
 * @file data_source.h
 * @brief Paginated, sorted, and filtered reactive abstract DataSource unifying
 * data-grid, virtual-scroll, table-view, and list-box pagination models.
 */

#ifndef CFC_DATA_SOURCE_H
#define CFC_DATA_SOURCE_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Column sort direction enumerator.
 */
typedef enum cfc_sort_direction {
  /** @brief Ascending order (`ORDER BY col ASC`). */
  CFC_SORT_ASC = 0,
  /** @brief Descending order (`ORDER BY col DESC`). */
  CFC_SORT_DESC = 1,
  /** @brief Unsorted / neutral order (omitted from `ORDER BY`). */
  CFC_SORT_NONE = 2
} cfc_sort_direction_e;

/**
 * @brief Sort descriptor pairing a column identifier with a sort direction.
 */
typedef struct cfc_sort_descriptor {
  /** @brief Non-NULL, non-empty column identifier string. */
  const char *column_id;
  /** @brief Requested sort direction (`ASC`, `DESC`, or `NONE`). */
  cfc_sort_direction_e direction;
} cfc_sort_descriptor_t;

/**
 * @brief Column filter comparison operator enumerator.
 */
typedef enum cfc_filter_op {
  /** @brief Substring match (`LIKE '%query%'`). */
  CFC_FILTER_CONTAINS = 0,
  /** @brief Exact equality match (`= ?`). */
  CFC_FILTER_EQUALS = 1,
  /** @brief Prefix match (`LIKE 'query%'`). */
  CFC_FILTER_STARTS_WITH = 2,
  /** @brief Strictly greater-than match (`> ?`). */
  CFC_FILTER_GT = 3,
  /** @brief Strictly less-than match (`< ?`). */
  CFC_FILTER_LT = 4
} cfc_filter_op_e;

/**
 * @brief Filter descriptor pairing a column identifier, comparison operator,
 * and query value string.
 */
typedef struct cfc_filter_descriptor {
  /** @brief Non-NULL, non-empty column identifier string. */
  const char *column_id;
  /** @brief Filter comparison operator. */
  cfc_filter_op_e op;
  /** @brief Non-NULL filter query string (may be `""`). */
  const char *query;
} cfc_filter_descriptor_t;

/**
 * @brief Snapshot of pagination, loading, and error telemetry for a
 * `cfc_data_source_t`.
 */
typedef struct cfc_data_source_state {
  /** @brief Total number of matching items across all pages. */
  uint32_t total_items;
  /** @brief Starting 0-based item offset of the current/requested page. */
  uint32_t offset;
  /** @brief Maximum item count requested for the current page. */
  uint32_t limit;
  /** @brief Number of items actually loaded in the current page. */
  uint32_t loaded_items;
  /** @brief `CFC_TRUE` while an asynchronous or synchronous fetch is active. */
  cfc_bool_e is_loading;
  /** @brief Error status from the most recent fetch/sort/filter operation. */
  cfc_error_e last_error;
} cfc_data_source_state_t;

/**
 * @brief Optional configuration parameters for `cfc_data_source_create`.
 */
typedef struct cfc_data_source_config {
  /** @brief Optional custom allocator (NULL uses default CRT allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional isolated signal graph (NULL uses default global graph). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Optional payload destructor invoked when `data_signal` replaces or
   * releases a loaded `void *page_data` pointer (NULL leaves ownership to
   * caller). */
  cfc_destructor_fn data_destructor_fn;
  /** @brief Default page size recorded in `state.limit` at creation. */
  uint32_t initial_limit;
} cfc_data_source_config_t;

/**
 * @brief Callback invoked by `cfc_data_source_fetch_page` to load a slice of
 * items `[offset, offset + limit)`.
 * @param ds Owning data source handle (may call `cfc_data_source_notify_loaded`
 * synchronously or asynchronously).
 * @param offset 0-based starting item offset.
 * @param limit Maximum number of items requested.
 * @param userdata Opaque user pointer registered with the callback.
 * @return `CFC_OK` on success (or in-flight async start), or error code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_data_source_fetch_page_fn)(
    cfc_data_source_t *ds, uint32_t offset, uint32_t limit, void *userdata);

/**
 * @brief Callback invoked by `cfc_data_source_set_sorts` when sort descriptors
 * change.
 * @param ds Owning data source handle.
 * @param sorts Array of active sort descriptors (`NULL` when `num_sorts == 0`).
 * @param num_sorts Number of sort descriptors in `sorts`.
 * @param userdata Opaque user pointer registered with the callback.
 * @return `CFC_OK` on success, or validation/query error code (on error, the
 * previous sort descriptors are preserved).
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_data_source_apply_sort_fn)(
    cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
    uint32_t num_sorts, void *userdata);

/**
 * @brief Callback invoked by `cfc_data_source_set_filters` when filter
 * descriptors change.
 * @param ds Owning data source handle.
 * @param filters Array of active filter descriptors (`NULL` when
 * `num_filters == 0`).
 * @param num_filters Number of filter descriptors in `filters`.
 * @param userdata Opaque user pointer registered with the callback.
 * @return `CFC_OK` on success, or validation/query error code (on error, the
 * previous filter descriptors are preserved).
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_data_source_apply_filter_fn)(
    cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters, void *userdata);

/**
 * @brief Creates a new abstract reactive `cfc_data_source_t` instance.
 * @param config Optional configuration struct (NULL uses defaults).
 * @param out_ds Non-NULL output pointer receiving created data source handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_create(
    const cfc_data_source_config_t *config, cfc_data_source_t **out_ds);

/**
 * @brief Destroys a `cfc_data_source_t`, releasing owned sort/filter copies and
 * reactive signals, and sets `*ds = NULL`.
 * @param ds Non-NULL address of data source handle pointer (`*ds` may be NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_data_source_destroy(cfc_data_source_t **ds);

/**
 * @brief Registers or clears the page-fetch callback on `ds`.
 * @param ds Non-NULL data source handle.
 * @param fetch_page_fn Page fetch callback (may be NULL to clear).
 * @param userdata Opaque user pointer passed to `fetch_page_fn`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL` if `ds` is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_set_fetch_page_callback(
    cfc_data_source_t *ds, cfc_data_source_fetch_page_fn fetch_page_fn,
    void *userdata);

/**
 * @brief Registers or clears the sort-application callback on `ds`.
 * @param ds Non-NULL data source handle.
 * @param apply_sort_fn Sort callback (may be NULL to clear).
 * @param userdata Opaque user pointer passed to `apply_sort_fn`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL` if `ds` is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_set_apply_sort_callback(
    cfc_data_source_t *ds, cfc_data_source_apply_sort_fn apply_sort_fn,
    void *userdata);

/**
 * @brief Registers or clears the filter-application callback on `ds`.
 * @param ds Non-NULL data source handle.
 * @param apply_filter_fn Filter callback (may be NULL to clear).
 * @param userdata Opaque user pointer passed to `apply_filter_fn`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL` if `ds` is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_set_apply_filter_callback(
    cfc_data_source_t *ds, cfc_data_source_apply_filter_fn apply_filter_fn,
    void *userdata);

/**
 * @brief Requests loading of page `[offset, offset + limit)`, marking
 * `state.is_loading = CFC_TRUE`, emitting `state_signal`, and invoking the
 * registered `fetch_page_fn`.
 * @param ds Non-NULL data source handle with a registered `fetch_page_fn`.
 * @param offset 0-based starting item offset.
 * @param limit Maximum number of items to fetch.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `ds` is NULL,
 * `CFC_ERR_UNSUPPORTED` if no `fetch_page_fn` is registered, or percolated
 * callback/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_fetch_page(
    cfc_data_source_t *ds, uint32_t offset, uint32_t limit);

/**
 * @brief Replaces active sort descriptors (deep-copying `column_id` strings)
 * and invokes `apply_sort_fn` if registered. On callback failure, the previous
 * sort descriptors remain unchanged.
 * @param ds Non-NULL data source handle.
 * @param sorts Array of sort descriptors (may be NULL when `num_sorts == 0`).
 * @param num_sorts Number of sort descriptors in `sorts`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or percolated
 * `apply_sort_fn` error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_set_sorts(
    cfc_data_source_t *ds, const cfc_sort_descriptor_t *sorts,
    uint32_t num_sorts);

/**
 * @brief Retrieves the currently active sort descriptors stored on `ds`.
 * @param ds Non-NULL data source handle.
 * @param out_sorts Non-NULL output receiving borrowed descriptor array pointer
 * (NULL when `num_sorts == 0`).
 * @param out_num_sorts Non-NULL output receiving descriptor count.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_get_sorts(
    const cfc_data_source_t *ds, const cfc_sort_descriptor_t **out_sorts,
    uint32_t *out_num_sorts);

/**
 * @brief Replaces active filter descriptors (deep-copying `column_id` and
 * `query` strings) and invokes `apply_filter_fn` if registered. On callback
 * failure, the previous filter descriptors remain unchanged.
 * @param ds Non-NULL data source handle.
 * @param filters Array of filter descriptors (may be NULL when
 * `num_filters == 0`).
 * @param num_filters Number of filter descriptors in `filters`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or percolated
 * `apply_filter_fn` error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_set_filters(
    cfc_data_source_t *ds, const cfc_filter_descriptor_t *filters,
    uint32_t num_filters);

/**
 * @brief Retrieves the currently active filter descriptors stored on `ds`.
 * @param ds Non-NULL data source handle.
 * @param out_filters Non-NULL output receiving borrowed descriptor array
 * pointer (NULL when `num_filters == 0`).
 * @param out_num_filters Non-NULL output receiving descriptor count.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_get_filters(
    const cfc_data_source_t *ds, const cfc_filter_descriptor_t **out_filters,
    uint32_t *out_num_filters);

/**
 * @brief Completes a page load, updating `loaded_items`, `total_items`,
 * clearing `is_loading` and `last_error`, and emitting `page_data` to
 * `data_signal` (plus any bound external data signal) and `&ds->state` to
 * `state_signal` (plus any bound external state signal).
 * @param ds Non-NULL data source handle.
 * @param page_data Loaded page payload pointer stored into `data_signal` (may
 * be NULL for empty pages).
 * @param loaded_items Number of items contained in `page_data`.
 * @param total_items Total matching items across all pages.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `ds` is NULL, or percolated
 * signal propagation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_data_source_notify_loaded(cfc_data_source_t *ds, void *page_data,
                              uint32_t loaded_items, uint32_t total_items);

/**
 * @brief Reports an asynchronous page-load failure, setting
 * `state.is_loading = CFC_FALSE` and `state.last_error = fetch_error`, and
 * emitting `state_signal`.
 * @param ds Non-NULL data source handle.
 * @param fetch_error Non-OK error status encountered during async loading.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL` if `ds` is NULL or `fetch_error`
 * is `CFC_OK`, or percolated signal propagation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_data_source_notify_error(cfc_data_source_t *ds, cfc_error_e fetch_error);

/**
 * @brief Copies a snapshot of `ds`'s current pagination/loading state into
 * `*out_state`.
 * @param ds Non-NULL data source handle.
 * @param out_state Non-NULL output receiving `cfc_data_source_state_t`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_get_state(
    const cfc_data_source_t *ds, cfc_data_source_state_t *out_state);

/**
 * @brief Retrieves the owned `CFC_SIGNAL_TYPE_POINTER` signal emitting
 * `const cfc_data_source_state_t *` on every state transition.
 * @param ds Non-NULL data source handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED` when
 * built with `CFC_NO_SIGNALS`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_get_state_signal(
    const cfc_data_source_t *ds, cfc_signal_t **out_signal);

/**
 * @brief Retrieves the owned `CFC_SIGNAL_TYPE_POINTER` signal emitting
 * `void *page_data` whenever `cfc_data_source_notify_loaded` completes.
 * @param ds Non-NULL data source handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED` when
 * built with `CFC_NO_SIGNALS`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_get_data_signal(
    const cfc_data_source_t *ds, cfc_signal_t **out_signal);

/**
 * @brief Binds (or unbinds with NULL) an external `CFC_SIGNAL_TYPE_POINTER`
 * signal mirrored on every state update (drop-in compatibility with
 * `ui_data_source_bind_state`).
 * @param ds Non-NULL data source handle.
 * @param state_signal Optional external `CFC_SIGNAL_TYPE_POINTER` signal (NULL
 * unbinds).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED` when
 * built with `CFC_NO_SIGNALS`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_bind_state_signal(
    cfc_data_source_t *ds, cfc_signal_t *state_signal);

/**
 * @brief Binds (or unbinds with NULL) an external `CFC_SIGNAL_TYPE_POINTER`
 * signal mirrored on every `cfc_data_source_notify_loaded` call (drop-in
 * compatibility with `ui_data_source_bind_data`).
 * @param ds Non-NULL data source handle.
 * @param data_signal Optional external `CFC_SIGNAL_TYPE_POINTER` signal (NULL
 * unbinds).
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or `CFC_ERR_UNSUPPORTED` when
 * built with `CFC_NO_SIGNALS`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_data_source_bind_data_signal(
    cfc_data_source_t *ds, cfc_signal_t *data_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_DATA_SOURCE_H */
