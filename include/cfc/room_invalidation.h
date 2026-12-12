/**
 * @file room_invalidation.h
 * @brief Android Room-inspired dynamic-bitset table InvalidationTracker,
 * transaction-deferred change coalescing, callback subscriptions, and monotonic
 * reactive INT64 table version signals.
 */

#ifndef CFC_ROOM_INVALIDATION_H
#define CFC_ROOM_INVALIDATION_H

/* clang-format off */
#include <stddef.h>
#include "c_orm_meta.h"
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Callback invoked when one or more subscribed tables commit changes.
 * @param db Owning Room database handle.
 * @param invalidated_tables Array of NUL-terminated table names within the
 * observer's subscription set that were invalidated.
 * @param num_tables Number of entries in invalidated_tables[] (>= 1).
 * @param userdata Opaque user pointer supplied at subscription time.
 * @return CFC_OK on success, or a cfc_error_e error code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_room_invalidation_cb)(
    cfc_room_db_t *db, const char *const *invalidated_tables, size_t num_tables,
    void *userdata);

/**
 * @brief Retrieves the InvalidationTracker handle attached to db.
 * @param db Non-NULL Room database handle.
 * @param out_inv Non-NULL output pointer receiving borrowed tracker handle.
 * @return CFC_OK on success, or CFC_ERR_INVAL if db or out_inv is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_db_get_invalidation(
    const cfc_room_db_t *db, cfc_room_invalidation_t **out_inv);

/**
 * @brief Registers (or resolves existing) a table name into a tracked bitset
 * slot, supporting >64 tables dynamically.
 * @param db Non-NULL Room database handle.
 * @param table_name Non-NULL, non-empty table identifier string.
 * @param out_slot Optional output pointer receiving the 0-based table slot
 * index (may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_register_table(
    cfc_room_db_t *db, const char *table_name, size_t *out_slot);

/**
 * @brief Registers a c-orm table metadata descriptor into a tracked table slot.
 * @param db Non-NULL Room database handle.
 * @param meta Non-NULL table metadata with non-NULL, non-empty meta->name.
 * @param out_slot Optional output pointer receiving the 0-based table slot
 * index (may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_register_meta(
    cfc_room_db_t *db, const c_orm_table_meta_t *meta, size_t *out_slot);

/**
 * @brief Queries the number of distinct tables registered in db's tracker.
 * @param db Non-NULL Room database handle.
 * @param out_count Non-NULL output pointer receiving tracked table count.
 * @return CFC_OK on success, or CFC_ERR_INVAL if db or out_count is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_get_table_count(
    const cfc_room_db_t *db, size_t *out_count);

/**
 * @brief Marks a single table dirty (auto-registering if needed); flushes
 * immediately when tx_depth == 0 or defers until outermost commit when inside a
 * transaction.
 * @param db Non-NULL Room database handle.
 * @param table_name Non-NULL, non-empty mutated table name.
 * @return CFC_OK on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_invalidation_notify_table(cfc_room_db_t *db, const char *table_name);

/**
 * @brief Marks multiple tables dirty atomically; flushes once when tx_depth ==
 * 0 or defers until outermost commit when inside a transaction.
 * @param db Non-NULL Room database handle.
 * @param table_names Non-NULL array of non-NULL, non-empty table names.
 * @param num_tables Number of table names in table_names[] (0 is a no-op).
 * @return CFC_OK on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_notify_tables(
    cfc_room_db_t *db, const char *const *table_names, size_t num_tables);

/**
 * @brief Subscribes a callback observer to committed changes on one or more
 * tables (auto-registering unknown table names).
 * @param db Non-NULL Room database handle.
 * @param table_names Non-NULL array of >= 1 non-NULL, non-empty table names.
 * @param num_tables Number of watched tables (must be >= 1).
 * @param callback_fn Non-NULL observer callback invoked on committed changes.
 * @param userdata Opaque user pointer forwarded to callback_fn.
 * @param out_sub_id Non-NULL output pointer receiving a non-zero subscription
 * ID for unsubscribing.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_subscribe(
    cfc_room_db_t *db, const char *const *table_names, size_t num_tables,
    cfc_room_invalidation_cb callback_fn, void *userdata, uint64_t *out_sub_id);

/**
 * @brief Removes a previously registered table invalidation observer.
 * @param db Non-NULL Room database handle.
 * @param sub_id Subscription ID returned by cfc_room_invalidation_subscribe.
 * @return CFC_OK on success, CFC_ERR_INVAL if db is NULL or sub_id == 0, or
 * CFC_ERR_NOT_FOUND if sub_id is not active.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_invalidation_unsubscribe(cfc_room_db_t *db, uint64_t sub_id);

/**
 * @brief Obtains a borrowed monotonic INT64 reactive version signal for
 * table_name that increments on every committed mutation to that table.
 * @param db Non-NULL Room database handle.
 * @param table_name Non-NULL, non-empty table name (auto-registered if needed).
 * @param out_version_signal Non-NULL output pointer receiving borrowed
 * cfc_signal_t * (owned by db and destroyed on cfc_room_db_close).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_invalidation_get_table_signal(
    cfc_room_db_t *db, const char *table_name,
    cfc_signal_t **out_version_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_INVALIDATION_H */
