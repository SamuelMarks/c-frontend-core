/**
 * @file room_dao.h
 * @brief Metadata-driven Room Data Access Objects (CRUD, batch, upsert,
 * partial/optimistic updates, paginated/raw queries, and live reactive observed
 * signals) built atop c-orm and InvalidationTracker.
 */

#ifndef CFC_ROOM_DAO_H
#define CFC_ROOM_DAO_H

/* clang-format off */
#include <stddef.h>
#include "c_orm_meta.h"
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/room_db.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Generic hydrated result array compatible with c-orm's Generic_Array
 * and C_ORM_STRUCT Model_Array types.
 */
typedef struct cfc_room_array {
  /** @brief Contiguous array of hydrated entity structs (meta->struct_size
   * each).
   */
  void *data;
  /** @brief Number of hydrated elements currently stored in data. */
  size_t length;
  /** @brief Total allocated element capacity of data. */
  size_t capacity;
} cfc_room_array_t;

/**
 * @brief Releases dynamically allocated column strings/blobs and loaded
 * relations inside a single hydrated entity struct (does not free entity
 * pointer itself).
 * @param meta Non-NULL table metadata describing entity.
 * @param entity Pointer to hydrated entity struct (NULL is a safe no-op).
 * @return CFC_OK on success, CFC_ERR_INVAL if meta is NULL, or mapped c-orm
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_entity_free_fields(const c_orm_table_meta_t *meta, void *entity);

/**
 * @brief Releases all element column/relation allocations and frees the data
 * buffer of a cfc_room_array_t (or C_ORM_STRUCT Model_Array), resetting
 * data = NULL, length = 0, capacity = 0.
 * @param meta Non-NULL table metadata describing array elements.
 * @param array Pointer to a cfc_room_array_t / Model_Array (NULL is a safe
 * no-op).
 * @return CFC_OK on success, CFC_ERR_INVAL if meta is NULL, or mapped c-orm
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_array_free(const c_orm_table_meta_t *meta, void *array);

/**
 * @brief Creates a typed metadata-driven DAO bound to db and registers meta
 * with db's InvalidationTracker.
 * @param db Non-NULL open Room database handle.
 * @param meta Non-NULL entity table metadata (meta->name and meta->struct_size
 * must be valid).
 * @param out_dao Non-NULL output pointer receiving created DAO handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_create(cfc_room_db_t *db, const c_orm_table_meta_t *meta,
                    cfc_room_dao_t **out_dao);

/**
 * @brief Destroys a DAO handle, unsubscribing and releasing any live observed
 * query signals owned by the DAO, and sets *dao = NULL.
 * @param dao Non-NULL address of DAO handle pointer (*dao may be NULL).
 * @return CFC_OK on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_destroy(cfc_room_dao_t **dao);

/**
 * @brief Retrieves the owning Room database handle of dao.
 * @param dao Non-NULL DAO handle.
 * @param out_db Non-NULL output pointer receiving borrowed cfc_room_db_t * (may
 * be NULL if db was already closed).
 * @return CFC_OK on success, or CFC_ERR_INVAL if dao or out_db is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_get_db(const cfc_room_dao_t *dao, cfc_room_db_t **out_db);

/**
 * @brief Retrieves the c-orm table metadata bound to dao.
 * @param dao Non-NULL DAO handle.
 * @param out_meta Non-NULL output pointer receiving const c_orm_table_meta_t *.
 * @return CFC_OK on success, or CFC_ERR_INVAL if dao or out_meta is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_get_meta(
    const cfc_room_dao_t *dao, const c_orm_table_meta_t **out_meta);

/**
 * @brief Inserts a single entity row and notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entity Non-NULL pointer to entity struct to insert.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_insert(cfc_room_dao_t *dao,
                                                          const void *entity);

/**
 * @brief Inserts a contiguous array of entity rows in bulk and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entities_array Non-NULL pointer to contiguous entity structs (when
 * count > 0).
 * @param count Number of entities to insert (0 is a no-op).
 * @param chunk_size Max rows per SQL statement (0 auto-calculates).
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_insert_batch(cfc_room_dao_t *dao, const void *entities_array,
                          size_t count, size_t chunk_size);

/**
 * @brief Upserts (INSERT ... ON CONFLICT DO UPDATE) a single entity row and
 * notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entity Non-NULL pointer to entity struct to upsert.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_upsert(cfc_room_dao_t *dao,
                                                          const void *entity);

/**
 * @brief Upserts a contiguous array of entity rows in bulk and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entities_array Non-NULL pointer to contiguous entity structs (when
 * count > 0).
 * @param count Number of entities to upsert (0 is a no-op).
 * @param chunk_size Max rows per SQL statement (0 auto-calculates).
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_upsert_batch(cfc_room_dao_t *dao, const void *entities_array,
                          size_t count, size_t chunk_size);

/**
 * @brief Updates an existing entity row by primary key and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entity Non-NULL pointer to entity struct with updated values and PK.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_update(cfc_room_dao_t *dao,
                                                          const void *entity);

/**
 * @brief Updates only the specified columns of an entity row by primary key and
 * notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entity Non-NULL pointer to entity struct with updated column values
 * and PK.
 * @param fields Non-NULL array of column names to update.
 * @param num_fields Number of column names in fields[] (must be >= 1).
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_update_partial(cfc_room_dao_t *dao, const void *entity,
                            const char *const *fields, size_t num_fields);

/**
 * @brief Updates an entity row using optimistic concurrency control on
 * version_column_name (expecting DB version == entity.version - 1).
 * @param dao Non-NULL DAO handle.
 * @param version_column_name Non-NULL, non-empty integer version column name.
 * @param entity Non-NULL pointer to entity struct carrying incremented version.
 * @return CFC_OK on success, CFC_ERR_CONFLICT on stale/missing version
 * mismatch, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_update_optimistic(
    cfc_room_dao_t *dao, const char *version_column_name, const void *entity);

/**
 * @brief Deletes an entity row matching entity's primary key and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entity Non-NULL pointer to entity struct identifying row to delete.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_delete(cfc_room_dao_t *dao,
                                                          const void *entity);

/**
 * @brief Deletes a row by int32_t primary key and notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param id Primary key integer value.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_delete_by_id_int32(cfc_room_dao_t *dao, int32_t id);

/**
 * @brief Deletes a row by string primary key and notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param id Non-NULL primary key string value.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_delete_by_id_string(cfc_room_dao_t *dao, const char *id);

/**
 * @brief Deletes all rows from dao's table and notifies InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_delete_all(cfc_room_dao_t *dao);

/**
 * @brief Finds and hydrates a single row by int32_t primary key.
 * @param dao Non-NULL DAO handle.
 * @param id Primary key integer value.
 * @param out_entity Non-NULL pointer to caller-allocated entity struct.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_find_by_id_int32(
    cfc_room_dao_t *dao, int32_t id, void *out_entity);

/**
 * @brief Finds and hydrates a single row by string primary key.
 * @param dao Non-NULL DAO handle.
 * @param id Non-NULL primary key string value.
 * @param out_entity Non-NULL pointer to caller-allocated entity struct.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_find_by_id_string(
    cfc_room_dao_t *dao, const char *id, void *out_entity);

/**
 * @brief Finds and hydrates a single row matching column_name = value.
 * @param dao Non-NULL DAO handle.
 * @param column_name Non-NULL, non-empty column name to filter on.
 * @param value Non-NULL string value to match.
 * @param out_entity Non-NULL pointer to caller-allocated entity struct.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_find_one_by_string(cfc_room_dao_t *dao, const char *column_name,
                                const char *value, void *out_entity);

/**
 * @brief Hydrates all rows from dao's table into out_array.
 * @param dao Non-NULL DAO handle.
 * @param out_array Non-NULL pointer to zero-initialized cfc_room_array_t (or
 * Model_Array). Free with cfc_room_array_free.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_find_all(cfc_room_dao_t *dao,
                                                            void *out_array);

/**
 * @brief Hydrates a paginated slice (LIMIT / OFFSET) of rows into out_array.
 * @param dao Non-NULL DAO handle.
 * @param limit Maximum number of rows to fetch.
 * @param offset Number of rows to skip.
 * @param out_array Non-NULL pointer to zero-initialized cfc_room_array_t (or
 * Model_Array). Free with cfc_room_array_free.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_find_paginated(
    cfc_room_dao_t *dao, size_t limit, size_t offset, void *out_array);

/**
 * @brief Executes a custom raw SELECT query and hydrates rows into out_array.
 * @param dao Non-NULL DAO handle.
 * @param sql Non-NULL NUL-terminated SELECT query string.
 * @param out_array Non-NULL pointer to zero-initialized cfc_room_array_t (or
 * Model_Array). Free with cfc_room_array_free.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_select_raw(cfc_room_dao_t *dao, const char *sql, void *out_array);

/**
 * @brief Checks whether a row exists with the given int32_t primary key.
 * @param dao Non-NULL DAO handle.
 * @param id Primary key integer value.
 * @param out_exists Non-NULL output pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_exists_int32(
    cfc_room_dao_t *dao, int32_t id, cfc_bool_e *out_exists);

/**
 * @brief Checks whether a row exists with the given string primary key.
 * @param dao Non-NULL DAO handle.
 * @param id Non-NULL primary key string value.
 * @param out_exists Non-NULL output pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_exists_string(
    cfc_room_dao_t *dao, const char *id, cfc_bool_e *out_exists);

/**
 * @brief Counts the total number of rows currently stored in dao's table.
 * @param dao Non-NULL DAO handle.
 * @param out_count Non-NULL output pointer receiving row count.
 * @return CFC_OK on success, CFC_ERR_INVAL, or mapped c-orm error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_count(cfc_room_dao_t *dao,
                                                         size_t *out_count);

/**
 * @brief Creates a live observed query signal (CFC_SIGNAL_TYPE_POINTER) holding
 * a heap-allocated entity struct pointer (or NULL when absent) that refreshes
 * automatically whenever InvalidationTracker commits changes on dao's table.
 * @param dao Non-NULL DAO handle.
 * @param id Primary key int32_t value to observe.
 * @param clone_destructor_fn Optional payload destructor releasing old
 * void *ptr_val snapshots (NULL uses cfc_free_ptr for flat structs without
 * owned string/relation pointers).
 * @param out_entity_signal Non-NULL output pointer receiving borrowed
 * cfc_signal_t * (owned by dao; released via cfc_room_dao_unobserve or
 * cfc_room_dao_destroy).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or query error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_observe_by_id_int32(
    cfc_room_dao_t *dao, int32_t id, cfc_destructor_fn clone_destructor_fn,
    cfc_signal_t **out_entity_signal);

/**
 * @brief Creates a live observed query signal (CFC_SIGNAL_TYPE_POINTER) holding
 * a heap-allocated cfc_room_array_t * snapshot of all table rows that refreshes
 * automatically whenever InvalidationTracker commits changes on dao's table.
 * @param dao Non-NULL DAO handle.
 * @param array_destructor_fn Optional payload destructor releasing old
 * cfc_room_array_t *ptr_val snapshots (NULL frees arr->data via
 * c_orm_system_free and arr via cfc_free_ptr for flat structs).
 * @param out_array_signal Non-NULL output pointer receiving borrowed
 * cfc_signal_t * (owned by dao; released via cfc_room_dao_unobserve or
 * cfc_room_dao_destroy).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or query error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_observe_all(
    cfc_room_dao_t *dao, cfc_destructor_fn array_destructor_fn,
    cfc_signal_t **out_array_signal);

/**
 * @brief Unsubscribes and destroys a live observed query signal previously
 * created on dao.
 * @param dao Non-NULL DAO handle.
 * @param observed_signal Non-NULL observed signal handle returned by
 * cfc_room_dao_observe_*.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOT_FOUND.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_dao_unobserve(cfc_room_dao_t *dao, cfc_signal_t *observed_signal);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_DAO_H */
