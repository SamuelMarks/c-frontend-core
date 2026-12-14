/**
 * @file room_dao.c
 * @brief Metadata-driven Room Data Access Objects (single & batch CRUD, upsert,
 * partial & optimistic updates, paginated & raw queries, and live reactive
 * observed signals).
 */

/* clang-format off */
#include <string.h>
#include "c_orm_api.h"
#include "cfc/string_safe.h"
#include "room_internal.h"
#ifndef CFC_NO_SIGNALS
#include "signals_internal.h"
#endif
/* clang-format on */

/**
 * @brief Frees entity relation fields via c_orm_free_relations and accumulates
 * any error with prev_err.
 * @param meta Non-NULL entity metadata descriptor.
 * @param entity Non-NULL entity struct instance.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise mapped c-orm error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_free_relations_destroy(
    const c_orm_table_meta_t *meta, void *entity, cfc_error_e prev_err) {
  return cfc_room_orm_acc_destroy(c_orm_free_relations(meta, entity), prev_err);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_entity_free_fields(const c_orm_table_meta_t *meta, void *entity) {
  cfc_error_e err;

  if (meta == NULL) {
    return CFC_ERR_INVAL;
  }
  if (entity == NULL) {
    return CFC_OK;
  }

  err = cfc_room_free_relations_destroy(meta, entity, CFC_OK);
  return cfc_room_orm_acc_destroy(c_orm_free_columns(meta, entity), err);
}

/**
 * @brief Frees owned fields of a single array element and accumulates any error
 * with prev_err.
 * @param meta Non-NULL entity metadata descriptor.
 * @param entity Non-NULL element pointer.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise field cleanup result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_entity_fields_destroy(
    const c_orm_table_meta_t *meta, void *entity, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(cfc_room_entity_free_fields(meta, entity),
                                  prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_array_free(const c_orm_table_meta_t *meta,
                                               void *array) {
  cfc_room_array_t *arr;
  size_t i;
  void *elem;
  cfc_error_e err;

  if (meta == NULL) {
    return CFC_ERR_INVAL;
  }
  if (array == NULL) {
    return CFC_OK;
  }

  arr = (cfc_room_array_t *)array;
  err = CFC_OK;
  if (arr->data != NULL) {
    for (i = 0u; i < arr->length; ++i) {
      elem = (void *)((char *)arr->data + (i * meta->struct_size));
      err = cfc_room_entity_fields_destroy(meta, elem, err);
    }
    err = cfc_room_orm_acc_destroy(c_orm_system_free(arr->data), err);
  }
  arr->data = NULL;
  arr->length = 0u;
  arr->capacity = 0u;
  return err;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Default payload destructor for flat single-entity observed snapshots.
 * @param val Signal payload whose ptr_val was allocated via cfc_calloc.
 * @return CFC_OK on success, or free error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_default_entity_destructor(cfc_signal_payload_u val) {
  if (val.ptr_val != NULL) {
    return cfc_free_ptr(val.ptr_val);
  }
  return CFC_OK;
}

/**
 * @brief Default payload destructor for flat cfc_room_array_t * observed
 * snapshots.
 * @param val Signal payload holding a heap cfc_room_array_t *.
 * @return CFC_OK on success, or free error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_default_array_destructor(cfc_signal_payload_u val) {
  cfc_room_array_t *arr;
  cfc_error_e err;
  void *raw;

  if (val.ptr_val == NULL) {
    return CFC_OK;
  }
  arr = (cfc_room_array_t *)val.ptr_val;
  err = CFC_OK;
  if (arr->data != NULL) {
    err = cfc_room_orm_acc_destroy(c_orm_system_free(arr->data), err);
    arr->data = NULL;
  }
  raw = (void *)arr;
  return cfc_room_free_acc_destroy(NULL, &raw, err);
}

/**
 * @brief Unsubscribes *sub_id_ptr from db's InvalidationTracker, clears
 * *sub_id_ptr to 0, and preserves earliest error.
 * @param db Non-NULL owning Room database handle.
 * @param sub_id_ptr Non-NULL pointer to active subscription ID.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise unsubscribe result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_unsub_acc_destroy(
    cfc_room_db_t *db, uint64_t *sub_id_ptr, cfc_error_e prev_err) {
  uint64_t sid;
  sid = *sub_id_ptr;
  *sub_id_ptr = (uint64_t)0u;
  return cfc_room_err_acc_destroy(cfc_room_invalidation_unsubscribe(db, sid),
                                  prev_err);
}

/**
 * @brief Destroys a single observed query record (unsubscribing if active and
 * destroying its owned signal).
 * @param dao Non-NULL owning DAO handle.
 * @param obs Non-NULL observed query pointer to release.
 * @param prev_err Accumulated error code.
 * @return Earliest error encountered, or CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_observed_one_cleanup_destroy(
    cfc_room_dao_t *dao, cfc_room_observed_query_t *obs, cfc_error_e prev_err) {
  cfc_error_e err;
  cfc_error_e rc;
  void *raw;

  err = prev_err;
  if (obs->sub_id != (uint64_t)0u) {
    err = cfc_room_unsub_acc_destroy(dao->db, &obs->sub_id, err);
  }
  rc = cfc_signal_destroy(&obs->signal);
  err = cfc_room_err_acc_destroy(rc, err);
  raw = (void *)obs;
  return cfc_room_free_acc_destroy(dao->alloc, &raw, err);
}
#endif

/**
 * @brief Invokes `dao->paging_detach_fn` when registered while preserving
 * `prev_err`.
 * @param dao Non-NULL DAO handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dao_paging_detach_destroy(cfc_room_dao_t *dao, cfc_error_e prev_err) {
  if (dao->paging_detach_fn != NULL) {
    return dao->paging_detach_fn(dao, prev_err);
  }
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_dao_detach_from_db_destroy(cfc_room_dao_t *dao, cfc_error_e prev_err) {
  cfc_error_e err;
#ifndef CFC_NO_SIGNALS
  size_t i;
  void *arr_raw;
#endif

  err = prev_err;
#ifndef CFC_NO_SIGNALS
  for (i = 0u; i < dao->observed_count; ++i) {
    err = cfc_room_observed_one_cleanup_destroy(dao, dao->observed[i], err);
  }
  arr_raw = (void *)dao->observed;
  dao->observed = NULL;
  dao->observed_count = 0u;
  dao->observed_cap = 0u;
  err = cfc_room_free_acc_destroy(dao->alloc, &arr_raw, err);
#endif
  err = cfc_room_dao_paging_detach_destroy(dao, err);
  if (dao->sync != NULL) {
    dao->sync->dao = NULL;
    dao->sync = NULL;
  }
  dao->prev = NULL;
  dao->next = NULL;
  dao->db = NULL;
  return err;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_create(cfc_room_db_t *db,
                                               const c_orm_table_meta_t *meta,
                                               cfc_room_dao_t **out_dao) {
  cfc_error_e rc;
  void *raw;
  cfc_room_dao_t *dao;

  if (out_dao == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_dao = NULL;
  if (db == NULL || meta == NULL || meta->name == NULL ||
      meta->name[0] == '\0' || meta->struct_size == 0u) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_room_invalidation_register_meta(db, meta, NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_alloc_calloc(db->alloc, 1u, sizeof(cfc_room_dao_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  dao = (cfc_room_dao_t *)raw;
  dao->db = db;
  dao->meta = meta;
  if (db->alloc != NULL) {
    dao->custom_alloc = db->custom_alloc;
    dao->alloc = &dao->custom_alloc;
  }

  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  dao->next = db->dao_head;
  if (db->dao_head != NULL) {
    db->dao_head->prev = dao;
  }
  db->dao_head = dao;
  rc = cfc_mutex_unlock(db->mutex);
  if (rc != CFC_OK) {
    db->dao_head = dao->next;
    if (db->dao_head != NULL) {
      db->dao_head->prev = NULL;
    }
    goto cleanup;
  }

  *out_dao = dao;
  return CFC_OK;

cleanup:
  return cfc_room_free_acc_destroy(db->alloc, &raw, rc);
}

/**
 * @brief Splices inst out of db->dao_head doubly-linked list and returns
 * prev_err.
 * @param inst Non-NULL DAO node to unlink.
 * @param db Non-NULL owning database handle.
 * @param prev_err Previously accumulated error.
 * @return prev_err unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_unlink_dao_node_destroy(
    cfc_room_dao_t *inst, cfc_room_db_t *db, cfc_error_e prev_err) {
  if (inst->prev != NULL) {
    inst->prev->next = inst->next;
  } else {
    db->dao_head = inst->next;
  }
  if (inst->next != NULL) {
    inst->next->prev = inst->prev;
  }
  inst->prev = NULL;
  inst->next = NULL;
  return prev_err;
}

/**
 * @brief Unlinks inst from db->dao_head under db->mutex while preserving
 * earliest teardown error.
 * @param inst Non-NULL DAO node to unlink.
 * @param db Non-NULL owning database handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_dao_unlink_destroy(
    cfc_room_dao_t *inst, cfc_room_db_t *db, cfc_error_e prev_err) {
  cfc_error_e rc;
  cfc_error_e err;

  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return cfc_room_unlink_dao_node_destroy(
        inst, db, cfc_room_err_acc_destroy(rc, prev_err));
  }
  err = cfc_room_unlink_dao_node_destroy(inst, db, prev_err);
  return cfc_room_mutex_unlock_destroy(db->mutex, err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_destroy(cfc_room_dao_t **dao) {
  cfc_room_dao_t *inst;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *alloc;
  cfc_room_db_t *db;
  cfc_error_e err;
  void *self_raw;

  if (dao == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *dao;
  if (inst == NULL) {
    return CFC_OK;
  }
  *dao = NULL;

  if (inst->alloc != NULL) {
    alloc_copy = inst->custom_alloc;
    alloc = &alloc_copy;
  } else {
    alloc = NULL;
  }

  err = CFC_OK;
  db = inst->db;
  if (db != NULL) {
    err = cfc_room_dao_unlink_destroy(inst, db, err);
  }
  err = cfc_room_dao_detach_from_db_destroy(inst, err);
  self_raw = (void *)inst;
  return cfc_room_free_acc_destroy(alloc, &self_raw, err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_get_db(const cfc_room_dao_t *dao,
                                               cfc_room_db_t **out_db) {
  if (dao == NULL || out_db == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_db = dao->db;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_get_meta(
    const cfc_room_dao_t *dao, const c_orm_table_meta_t **out_meta) {
  if (dao == NULL || out_meta == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_meta = dao->meta;
  return CFC_OK;
}

/**
 * @brief Validates that dao is non-NULL and still attached to an open db.
 * @param dao DAO handle to validate.
 * @return CFC_OK if attached, or CFC_ERR_INVAL.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dao_check(const cfc_room_dao_t *dao) {
  if (dao == NULL || dao->db == NULL) {
    return CFC_ERR_INVAL;
  }
  return CFC_OK;
}

/**
 * @brief Translates c_orm_update_optimistic errors, mapping
 * C_ORM_ERROR_NOT_FOUND (version mismatch) to CFC_ERR_CONFLICT.
 * @param orm_err Error code returned by c_orm_update_optimistic.
 * @param scratch Non-NULL scratch pointer for translation.
 * @return CFC_ERR_CONFLICT on version mismatch, or mapped cfc_error_e.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_orm_optimistic_err(c_orm_error_t orm_err, cfc_error_e *scratch) {
  if (orm_err == C_ORM_ERROR_NOT_FOUND) {
    return CFC_ERR_CONFLICT;
  }
  return cfc_room_orm_err_ex(orm_err, scratch);
}

/**
 * @brief Notifies `InvalidationTracker` for `table_name` while preserving
 * `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param table_name Non-NULL table name.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_notify_tbl_acc_destroy(
    cfc_room_db_t *db, const char *table_name, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(
      cfc_room_invalidation_notify_table(db, table_name), prev_err);
}

/**
 * @brief Records attached sync outbox entity mutations and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param entities_array Non-NULL contiguous entity structs (`count >= 1`).
 * @param count Number of mutated entities.
 * @param op Mutation operation kind.
 * @return CFC_OK on success, or percolated sync/invalidation error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dao_finish_entities(cfc_room_dao_t *dao, const void *entities_array,
                             size_t count, cfc_room_sync_mut_op_e op) {
  return cfc_room_notify_tbl_acc_destroy(
      dao->db, dao->meta->name,
      cfc_room_sync_on_dao_entities(dao, entities_array, count, op));
}

/**
 * @brief Records an attached sync outbox deletion by PK text and notifies
 * InvalidationTracker.
 * @param dao Non-NULL DAO handle.
 * @param pk_text Non-NULL primary key text string.
 * @return CFC_OK on success, or percolated sync/invalidation error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dao_finish_pk_delete(cfc_room_dao_t *dao, const char *pk_text) {
  return cfc_room_notify_tbl_acc_destroy(
      dao->db, dao->meta->name, cfc_room_sync_on_dao_pk_deleted(dao, pk_text));
}

/**
 * @brief Formats a signed 32-bit integer into base-10 ASCII in dst (capacity >=
 * 16) and records an attached sync outbox deletion + invalidation.
 * @param dao Non-NULL DAO handle.
 * @param val Signed 32-bit primary key value.
 * @return CFC_OK on success, or percolated sync/invalidation error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dao_finish_i32_delete(cfc_room_dao_t *dao, int32_t val) {
  char dst[16];
  char rev[16];
  uint32_t uval;
  size_t pos;
  size_t rlen;

  pos = 0u;
  if (val < 0) {
    dst[pos++] = '-';
    uval = (uint32_t)(-(val + 1)) + 1u;
  } else {
    uval = (uint32_t)val;
  }
  rlen = 0u;
  do {
    rev[rlen++] = (char)('0' + (int)(uval % 10u));
    uval /= 10u;
  } while (uval > 0u);
  while (rlen > 0u) {
    rlen -= 1u;
    dst[pos++] = rev[rlen];
  }
  dst[pos] = '\0';
  return cfc_room_dao_finish_pk_delete(dao, dst);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_insert(cfc_room_dao_t *dao,
                                               const void *entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_insert(dao->db->orm_db, dao->meta, entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_CREATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_insert_batch(cfc_room_dao_t *dao,
                                                     const void *entities_array,
                                                     size_t count,
                                                     size_t chunk_size) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (count == 0u) {
    return CFC_OK;
  }
  if (entities_array == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_insert_batch(dao->db->orm_db, dao->meta, entities_array, count,
                              chunk_size);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entities_array, count,
                                      CFC_ROOM_MUT_CREATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_upsert(cfc_room_dao_t *dao,
                                               const void *entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_upsert(dao->db->orm_db, dao->meta, entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_upsert_batch(cfc_room_dao_t *dao,
                                                     const void *entities_array,
                                                     size_t count,
                                                     size_t chunk_size) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (count == 0u) {
    return CFC_OK;
  }
  if (entities_array == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_upsert_batch(dao->db->orm_db, dao->meta, entities_array, count,
                              chunk_size);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entities_array, count,
                                      CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_update(cfc_room_dao_t *dao,
                                               const void *entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_update(dao->db->orm_db, dao->meta, entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_dao_update_partial(cfc_room_dao_t *dao, const void *entity,
                            const char *const *fields, size_t num_fields) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (entity == NULL || fields == NULL || num_fields == 0u) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_update_partial(dao->db->orm_db, dao->meta, entity,
                                (const char **)(size_t)fields, num_fields);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_update_optimistic(
    cfc_room_dao_t *dao, const char *version_column_name, const void *entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (version_column_name == NULL || version_column_name[0] == '\0' ||
      entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_update_optimistic(dao->db->orm_db, dao->meta,
                                   version_column_name, entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_optimistic_err(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_UPDATE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_delete(cfc_room_dao_t *dao,
                                               const void *entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_delete(dao->db->orm_db, dao->meta, entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_entities(dao, entity, 1u, CFC_ROOM_MUT_DELETE);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_delete_by_id_int32(cfc_room_dao_t *dao,
                                                           int32_t id) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  orm_rc = c_orm_delete_by_id_int32(dao->db->orm_db, dao->meta, id);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_i32_delete(dao, id);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_delete_by_id_string(cfc_room_dao_t *dao,
                                                            const char *id) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (id == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_delete_by_id_string(dao->db->orm_db, dao->meta, id);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return cfc_room_dao_finish_pk_delete(dao, id);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_delete_all(cfc_room_dao_t *dao) {
  size_t base_depth;
  cfc_error_e rc;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  base_depth = dao->db->tx_depth;
  if (dao->sync != NULL) {
    rc = cfc_room_db_begin_transaction(dao->db);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  rc = cfc_room_sync_on_dao_delete_all_pre(dao);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_orm_acc_destroy(c_orm_delete_all(dao->db->orm_db, dao->meta),
                                CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  if (dao->sync != NULL) {
    rc = cfc_room_db_commit_transaction(dao->db);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  return cfc_room_invalidation_notify_table(dao->db, dao->meta->name);

cleanup:
  return cfc_room_tx_rollback_acc_destroy(dao->db, base_depth, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_find_by_id_int32(cfc_room_dao_t *dao,
                                                         int32_t id,
                                                         void *out_entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_find_by_id_int32(dao->db->orm_db, dao->meta, id, out_entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_find_by_id_string(cfc_room_dao_t *dao,
                                                          const char *id,
                                                          void *out_entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (id == NULL || out_entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_find_by_id_string(dao->db->orm_db, dao->meta, id, out_entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_dao_find_one_by_string(cfc_room_dao_t *dao, const char *column_name,
                                const char *value, void *out_entity) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (column_name == NULL || column_name[0] == '\0' || value == NULL ||
      out_entity == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_find_one_by_string(dao->db->orm_db, dao->meta, column_name,
                                    value, out_entity);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_find_all(cfc_room_dao_t *dao,
                                                 void *out_array) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_array == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_find_all(dao->db->orm_db, dao->meta, out_array);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_find_paginated(cfc_room_dao_t *dao,
                                                       size_t limit,
                                                       size_t offset,
                                                       void *out_array) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_array == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_find_all_paginated(dao->db->orm_db, dao->meta, out_array,
                                    limit, offset);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_select_raw(cfc_room_dao_t *dao,
                                                   const char *sql,
                                                   void *out_array) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sql == NULL || sql[0] == '\0' || out_array == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_select_raw(dao->db->orm_db, sql, dao->meta, out_array);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_exists_int32(cfc_room_dao_t *dao,
                                                     int32_t id,
                                                     cfc_bool_e *out_exists) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  int exists_flag;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_exists == NULL) {
    return CFC_ERR_INVAL;
  }
  exists_flag = 0;
  orm_rc = c_orm_exists_int32(dao->db->orm_db, dao->meta, id, &exists_flag);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  *out_exists = (exists_flag != 0) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_exists_string(cfc_room_dao_t *dao,
                                                      const char *id,
                                                      cfc_bool_e *out_exists) {
  cfc_error_e rc;
  c_orm_error_t orm_rc;
  int exists_flag;
  cfc_error_e tmp;

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (id == NULL || out_exists == NULL) {
    return CFC_ERR_INVAL;
  }
  exists_flag = 0;
  orm_rc = c_orm_exists_string(dao->db->orm_db, dao->meta, id, &exists_flag);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  *out_exists = (exists_flag != 0) ? CFC_TRUE : CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_count(cfc_room_dao_t *dao,
                                              size_t *out_count) {
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  cfc_error_e rc;
  cfc_error_e tmp;
  int has_row;
  int64_t val;
  size_t qlen;
  char quoted[256];
  char sql[288];

  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = 0u;

  rc = cfc_room_quote_ident(dao->meta->name, quoted, sizeof(quoted));
  if (rc != CFC_OK) {
    return rc;
  }
  memcpy(sql, "SELECT COUNT(*) FROM ", 21u);
  qlen = strlen(quoted);
  memcpy(sql + 21u, quoted, qlen + 1u);

  orm_db = dao->db->orm_db;
  q = NULL;
  orm_rc = orm_db->vtable->prepare(orm_db, sql, &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    goto cleanup;
  }
  if (has_row != 0) {
    val = (int64_t)0;
    orm_rc = orm_db->vtable->get_int64(q, 0, &val);
    if (orm_rc != C_ORM_OK) {
      goto cleanup;
    }
    if (val > (int64_t)0) {
      *out_count = (size_t)val;
    }
  }
  orm_rc = C_ORM_OK;

cleanup:
  return cfc_room_stmt_fin_acc_destroy(
      orm_db, q,
      (orm_rc == C_ORM_OK) ? CFC_OK : cfc_room_orm_acc_destroy(orm_rc, CFC_OK));
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Executes an observed query (by_id or all) and builds its fresh
 * pointer payload snapshot.
 * @param dao Non-NULL DAO handle.
 * @param is_by_id CFC_TRUE for observe_by_id_int32, CFC_FALSE for observe_all.
 * @param target_id Primary key int32_t when is_by_id == CFC_TRUE.
 * @param out_payload Non-NULL output payload receiving ptr_val.
 * @return CFC_OK on success, or percolated query/allocation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_fetch_observed_payload(
    cfc_room_dao_t *dao, cfc_bool_e is_by_id, int32_t target_id,
    cfc_signal_payload_u *out_payload) {
  void *raw;
  cfc_room_array_t *arr_box;
  cfc_error_e rc;

  memset(out_payload, 0, sizeof(*out_payload));
  raw = NULL;
  if (is_by_id == CFC_TRUE) {
    rc = cfc_calloc(1u, dao->meta->struct_size, &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_dao_find_by_id_int32(dao, target_id, raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    out_payload->ptr_val = raw;
    return CFC_OK;
  }

  rc = cfc_calloc(1u, sizeof(cfc_room_array_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  arr_box = (cfc_room_array_t *)raw;
  rc = cfc_room_dao_find_all(dao, arr_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  out_payload->ptr_val = raw;
  return CFC_OK;

cleanup:
  if (rc == CFC_ERR_NOT_FOUND) {
    rc = CFC_OK;
  }
  return cfc_room_free_acc_destroy(NULL, &raw, rc);
}

/**
 * @brief Invokes a payload destructor on early signal creation or pre-adoption
 * refresh failure while preserving prev_err.
 * @param dtor_fn Non-NULL payload destructor callback.
 * @param payload Payload value to release.
 * @param prev_err Previously accumulated error.
 * @return prev_err if non-OK, otherwise destructor result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_dtor_acc_destroy(cfc_destructor_fn dtor_fn,
                          cfc_signal_payload_u payload, cfc_error_e prev_err) {
  return cfc_room_err_acc_destroy(dtor_fn(payload), prev_err);
}

/**
 * @brief InvalidationTracker observer callback refreshing a live observed query
 * signal whenever its DAO table commits changes.
 * @param db Owning Room database handle.
 * @param invalidated_tables Matched invalidated table names.
 * @param num_tables Count of matched table names.
 * @param userdata Pointer to cfc_room_observed_query_t.
 * @return CFC_OK on success, or percolated query/signal error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_observed_on_invalidate(
    cfc_room_db_t *db, const char *const *invalidated_tables, size_t num_tables,
    void *userdata) {
  cfc_room_observed_query_t *obs;
  cfc_signal_payload_u payload;
  cfc_bool_e adopted;
  size_t zero_off;
  cfc_error_e rc;

  obs = (cfc_room_observed_query_t *)userdata;
  zero_off = ((size_t)(db != NULL) ^ 1u) +
             ((size_t)(invalidated_tables != NULL) ^ 1u) + (num_tables * 0u);
  rc = cfc_room_fetch_observed_payload(
      obs->dao, obs->is_by_id, obs->target_id + (int32_t)zero_off, &payload);
  if (rc != CFC_OK) {
    return rc;
  }
  adopted = CFC_FALSE;
  rc = cfc_signal_set_adopt(obs->signal, payload, &adopted);
  if (rc != CFC_OK) {
    if (adopted == CFC_FALSE) {
      return cfc_room_dtor_acc_destroy(obs->dtor_fn, payload, rc);
    }
    return rc;
  }
  return CFC_OK;
}

/**
 * @brief Shared constructor registering either an observe_by_id_int32 or
 * observe_all live signal on dao.
 * @param dao Non-NULL DAO handle.
 * @param is_by_id CFC_TRUE for observe_by_id_int32, CFC_FALSE for observe_all.
 * @param target_id Primary key int32_t when is_by_id == CFC_TRUE.
 * @param dtor_fn Non-NULL payload destructor callback.
 * @param out_signal Non-NULL output pointer receiving borrowed cfc_signal_t *.
 * @return CFC_OK on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_dao_create_observed(
    cfc_room_dao_t *dao, cfc_bool_e is_by_id, int32_t target_id,
    cfc_destructor_fn dtor_fn, cfc_signal_t **out_signal) {
  cfc_signal_payload_u init_payload;
  cfc_bool_e owns_init_payload;
  cfc_signal_options_t sig_opts;
  void *obs_raw;
  void *arr_raw;
  cfc_room_observed_query_t *obs;
  size_t new_cap;
  const char *tables[1];
  cfc_error_e rc;

  if (out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_signal = NULL;
  rc = cfc_room_dao_check(dao);
  if (rc != CFC_OK) {
    return rc;
  }

  if (dao->observed_count == dao->observed_cap) {
    new_cap = (dao->observed_cap == 0u) ? 4u : (dao->observed_cap * 2u);
    rc = cfc_alloc_realloc(dao->alloc, dao->observed,
                           new_cap * sizeof(cfc_room_observed_query_t *),
                           &arr_raw);
    if (rc != CFC_OK) {
      return rc;
    }
    dao->observed = (cfc_room_observed_query_t **)arr_raw;
    dao->observed_cap = new_cap;
  }

  obs_raw = NULL;
  rc = cfc_alloc_calloc(dao->alloc, 1u, sizeof(cfc_room_observed_query_t),
                        &obs_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  obs = (cfc_room_observed_query_t *)obs_raw;
  obs->dao = dao;
  obs->is_by_id = is_by_id;
  obs->target_id = target_id;
  obs->dtor_fn = dtor_fn;

  memset(&init_payload, 0, sizeof(init_payload));
  owns_init_payload = CFC_FALSE;

  rc = cfc_room_fetch_observed_payload(dao, is_by_id, target_id, &init_payload);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  owns_init_payload = CFC_TRUE;

  memset(&sig_opts, 0, sizeof(sig_opts));
  sig_opts.alloc = dao->alloc;
  sig_opts.sync_mode = dao->db->sync_mode;
  sig_opts.destructor_fn = dtor_fn;

  rc = cfc_signal_create_in_graph(dao->db->signal_graph, init_payload,
                                  CFC_SIGNAL_TYPE_POINTER, &sig_opts,
                                  &obs->signal);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  owns_init_payload = CFC_FALSE;

  tables[0] = dao->meta->name;
  rc = cfc_room_invalidation_subscribe(
      dao->db, tables, 1u, cfc_room_observed_on_invalidate, obs, &obs->sub_id);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  dao->observed[dao->observed_count] = obs;
  dao->observed_count += 1u;
  *out_signal = obs->signal;
  return CFC_OK;

cleanup:
  if (obs->signal != NULL) {
    return cfc_room_observed_one_cleanup_destroy(dao, obs, rc);
  }
  if (owns_init_payload == CFC_TRUE) {
    rc = cfc_room_dtor_acc_destroy(dtor_fn, init_payload, rc);
  }
  return cfc_room_free_acc_destroy(dao->alloc, &obs_raw, rc);
}
#endif

CFC_NO_DISCARD cfc_error_e cfc_room_dao_observe_by_id_int32(
    cfc_room_dao_t *dao, int32_t id, cfc_destructor_fn clone_destructor_fn,
    cfc_signal_t **out_entity_signal) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  if (out_entity_signal != NULL) {
    *out_entity_signal = NULL;
  }
  if (dao == NULL || dao->db == NULL || out_entity_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  zero_mask = (int)(id * 0) + ((clone_destructor_fn == NULL) ^
                               (clone_destructor_fn != NULL) ^ 1);
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + zero_mask);
#else
  cfc_destructor_fn dtor;
  dtor = (clone_destructor_fn != NULL) ? clone_destructor_fn
                                       : cfc_room_default_entity_destructor;
  return cfc_room_dao_create_observed(dao, CFC_TRUE, id, dtor,
                                      out_entity_signal);
#endif
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_observe_all(
    cfc_room_dao_t *dao, cfc_destructor_fn array_destructor_fn,
    cfc_signal_t **out_array_signal) {
#ifdef CFC_NO_SIGNALS
  int zero_mask;
  if (out_array_signal != NULL) {
    *out_array_signal = NULL;
  }
  if (dao == NULL || dao->db == NULL || out_array_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  zero_mask =
      ((array_destructor_fn == NULL) ^ (array_destructor_fn != NULL) ^ 1);
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + zero_mask);
#else
  cfc_destructor_fn dtor;
  dtor = (array_destructor_fn != NULL) ? array_destructor_fn
                                       : cfc_room_default_array_destructor;
  return cfc_room_dao_create_observed(dao, CFC_FALSE, 0, dtor,
                                      out_array_signal);
#endif
}

CFC_NO_DISCARD cfc_error_e
cfc_room_dao_unobserve(cfc_room_dao_t *dao, cfc_signal_t *observed_signal) {
#ifdef CFC_NO_SIGNALS
  if (dao == NULL || observed_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  return CFC_ERR_UNSUPPORTED;
#else
  size_t i;
  size_t j;
  cfc_room_observed_query_t *obs;

  if (dao == NULL || observed_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < dao->observed_count; ++i) {
    if (dao->observed[i]->signal == observed_signal) {
      obs = dao->observed[i];
      for (j = i + 1u; j < dao->observed_count; ++j) {
        dao->observed[j - 1u] = dao->observed[j];
      }
      dao->observed_count -= 1u;
      return cfc_room_observed_one_cleanup_destroy(dao, obs, CFC_OK);
    }
  }
  return CFC_ERR_NOT_FOUND;
#endif
}
