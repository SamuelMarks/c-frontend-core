/**
 * @file room_paging.h
 * @brief Room DAO Paging Source Bridge connecting `cfc_room_dao_t`,
 * `c_orm_query_builder.h`, and `cfc_room_invalidation_t` to
 * `cfc_data_source_t`.
 */

#ifndef CFC_ROOM_PAGING_H
#define CFC_ROOM_PAGING_H

/* clang-format off */
#include <stddef.h>
#include "cfc/data_source.h"
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/room_dao.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Creates a Room DAO paging bridge and its managed `cfc_data_source_t`,
 * subscribing to `cfc_room_invalidation_t` on `dao`'s table and loading the
 * initial page `[0, page_size)`.
 *
 * Sort and filter `column_id` values applied to `*out_ds` are validated
 * strictly against `dao`'s `c_orm_table_meta_t` columns to prevent SQL
 * injection, and queries are compiled with parameterized `WHERE` / `LIKE` /
 * `ORDER BY` / `LIMIT` / `OFFSET` + `COUNT(*)` via `c_orm_query_builder.h`.
 *
 * The `data_signal` of `*out_ds` emits a `const cfc_room_array_t *` pointing to
 * the currently loaded page entities. `*out_ds` is owned by `*out_paging` and
 * is destroyed automatically by `cfc_room_paging_destroy`.
 *
 * @param dao Non-NULL open Room DAO handle.
 * @param page_size Default page size (must be `>= 1`).
 * @param out_ds Non-NULL output receiving borrowed `cfc_data_source_t *` owned
 * by `*out_paging`.
 * @param out_paging Non-NULL output receiving created `cfc_room_paging_t *`
 * handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or mapped DB
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_paging_create(
    cfc_room_dao_t *dao, uint32_t page_size, cfc_data_source_t **out_ds,
    cfc_room_paging_t **out_paging);

/**
 * @brief Unsubscribes from `cfc_room_invalidation_t`, destroys the managed
 * `cfc_data_source_t` and hydrated page snapshot, and sets `*paging = NULL`.
 * @param paging Non-NULL address of paging handle pointer (`*paging` may be
 * NULL).
 * @return `CFC_OK` on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_paging_destroy(cfc_room_paging_t **paging);

/**
 * @brief Retrieves the managed `cfc_data_source_t *` owned by `paging`.
 * @param paging Non-NULL Room paging handle.
 * @param out_ds Non-NULL output receiving borrowed `cfc_data_source_t *`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_paging_get_data_source(
    const cfc_room_paging_t *paging, cfc_data_source_t **out_ds);

/**
 * @brief Retrieves the most recently loaded `cfc_room_array_t` page snapshot
 * from `paging`.
 * @param paging Non-NULL Room paging handle.
 * @param out_items Non-NULL output receiving borrowed `const cfc_room_array_t
 * *` (always non-NULL while `paging` is alive; `length == 0` when empty).
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_paging_get_current_items(
    const cfc_room_paging_t *paging, const cfc_room_array_t **out_items);

/**
 * @brief Re-executes the active `(offset, limit)` page and `COUNT(*)` query
 * immediately.
 * @param paging Non-NULL Room paging handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or mapped DB/OOM error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_paging_reload(cfc_room_paging_t *paging);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_PAGING_H */
