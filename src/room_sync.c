/**
 * @file room_sync.c
 * @brief Room offline-first synchronization push/pull delta execution, 4-policy
 * conflict resolution, remote entity hydration, and bidirectional sync runner.
 */

/* clang-format off */
#include <string.h>
#include "c_orm_api.h"
#include "cfc/string_safe.h"
#include "room_sync_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Entity Box Cleanup, Timestamp Extraction & Suppressed Local Mutations      */
/* ========================================================================== */

/**
 * @brief Frees hydrated entity columns/relations/reflected fields and frees the
 * entity buffer `*entity_ptr` via `sync->alloc`, preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param entity_ptr Non-NULL address of entity buffer pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_entity_box_destroy(
    const cfc_room_sync_t *sync, void **entity_ptr, cfc_error_e prev_err) {
  void *box;

  box = *entity_ptr;
  *entity_ptr = NULL;
  return cfc_room_free_acc_destroy(
      sync->alloc, &box,
      cfc_room_codec_entity_fields_destroy(
          sync->dao->meta, sync->json_codec.reflect_type, box, prev_err));
}

/**
 * @brief Frees SQLite-hydrated (`c-orm`) entity columns/relations without
 * invoking `cdd-c` reflection cleanup and frees `*entity_ptr` via
 * `sync->alloc`, preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param entity_ptr Non-NULL address of local entity buffer pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_local_entity_box_destroy(
    const cfc_room_sync_t *sync, void **entity_ptr, cfc_error_e prev_err) {
  void *box;

  box = *entity_ptr;
  *entity_ptr = NULL;
  return cfc_room_free_acc_destroy(sync->alloc, &box,
                                   cfc_room_codec_entity_fields_destroy(
                                       sync->dao->meta, NULL, box, prev_err));
}

/**
 * @brief Frees hydrated entity columns/relations/reflected fields in-place on
 * `entity` while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param entity Non-NULL entity struct buffer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_clear_entity_fields_destroy(
    const cfc_room_sync_t *sync, void *entity, cfc_error_e prev_err) {
  return cfc_room_codec_entity_fields_destroy(
      sync->dao->meta, sync->json_codec.reflect_type, entity, prev_err);
}

/**
 * @brief Frees an optional heap C string `*str_ptr` via `alloc` while
 * preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param str_ptr Non-NULL address of string pointer (`*str_ptr` may be NULL).
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_cstr_destroy(
    const cfc_allocator_t *alloc, char **str_ptr, cfc_error_e prev_err) {
  void *raw;

  raw = (void *)(*str_ptr);
  *str_ptr = NULL;
  return cfc_room_free_acc_destroy(alloc, &raw, prev_err);
}

/**
 * @brief Extracts an integer `updated_at` timestamp from `entity` when
 * `sync->updated_at_column` exists on `meta`, falling back to `fallback_ts`.
 * @param sync Non-NULL sync engine handle with attached `dao`.
 * @param entity Optional entity struct pointer (may be NULL).
 * @param fallback_ts Fallback timestamp when column is absent or NULL.
 * @param out_ts Non-NULL output receiving extracted timestamp or `fallback_ts`.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_entity_updated_at_destroy(
    const cfc_room_sync_t *sync, const void *entity, int64_t fallback_ts,
    int64_t *out_ts, cfc_error_e prev_err) {
  const c_orm_table_meta_t *meta;
  size_t i;
  const void *fptr;
  int32_t v32;
  int64_t v64;

  *out_ts = fallback_ts;
  if (entity == NULL) {
    return prev_err;
  }
  meta = sync->dao->meta;
  for (i = 0u; i < meta->num_columns; ++i) {
    if (strcmp(meta->columns[i].name, sync->updated_at_column) == 0) {
      fptr = (const void *)((const char *)entity + meta->columns[i].offset);
      if (meta->columns[i].type == C_ORM_TYPE_INT64) {
        memcpy(&v64, fptr, sizeof(v64));
        *out_ts = v64;
        return prev_err;
      }
      if (meta->columns[i].type == C_ORM_TYPE_INT32) {
        memcpy(&v32, fptr, sizeof(v32));
        *out_ts = (int64_t)v32;
        return prev_err;
      }
    }
  }
  return prev_err;
}

/**
 * @brief Upserts `entity` on `sync->dao` with `suppress_outbox` temporarily
 * enabled.
 * @param sync Non-NULL sync engine handle.
 * @param entity Non-NULL entity struct to upsert.
 * @return `CFC_OK` on success, or percolated DAO error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_upsert_suppressed(cfc_room_sync_t *sync, const void *entity) {
  cfc_error_e rc;

  sync->suppress_outbox = CFC_TRUE;
  rc = cfc_room_dao_upsert(sync->dao, entity);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  sync->suppress_outbox = CFC_FALSE;
  return rc;
}

/**
 * @brief Deletes `pk_text` locally on `sync->dao` with `suppress_outbox`
 * temporarily enabled.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_suppressed(cfc_room_sync_t *sync, const char *pk_text) {
  cfc_error_e rc;

  sync->suppress_outbox = CFC_TRUE;
  rc = cfc_room_sync_delete_local_raw(sync->dao, pk_text);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  sync->suppress_outbox = CFC_FALSE;
  return rc;
}

/**
 * @brief Upserts `entity` into `sync->dao` with `suppress_outbox = CFC_TRUE`,
 * deleting the old `orig_pk_text` row first if the server reassigned a new PK.
 * @param sync Non-NULL sync engine handle.
 * @param orig_pk_text Original local PK text (may equal new PK).
 * @param entity Non-NULL canonical entity struct to store locally.
 * @param etag Optional server ETag to associate with the clean row.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_store_canonical_entity(
    cfc_room_sync_t *sync, const char *orig_pk_text, const void *entity,
    const char *etag) {
  cfc_room_db_t *db;
  size_t base_depth;
  char new_pk[256];
  cfc_error_e rc;

  rc = cfc_room_sync_extract_pk_text(sync->dao->meta, entity, new_pk,
                                     sizeof(new_pk));
  if (rc != CFC_OK) {
    return rc;
  }
  db = sync->dao->db;
  base_depth = db->tx_depth;
  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    return rc;
  }
  if (strcmp(orig_pk_text, new_pk) != 0) {
    rc = cfc_room_sync_delete_suppressed(sync, orig_pk_text);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_sync_delete_outbox_row(sync, orig_pk_text);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = cfc_room_sync_upsert_suppressed(sync, entity);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_mark_row_clean(sync, new_pk, etag);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_commit_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  return CFC_OK;

cleanup:
  return cfc_room_tx_rollback_acc_destroy(db, base_depth, rc);
}

/* ========================================================================== */
/* Conflict Resolution & Push Phase                                           */
/* ========================================================================== */

/**
 * @brief Evaluates the configured conflict policy between `local_entity` (NULL
 * when `LOCAL_DELETED`) and `server_entity` (NULL when omitted by server).
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Primary key text of conflicting row.
 * @param local_updated_at Outbox `local_updated_at` timestamp.
 * @param local_entity Optional local entity struct pointer.
 * @param server_entity Optional server entity struct pointer.
 * @param out_merged Pre-zeroed buffer of `meta->struct_size` bytes populated on
 * `CFC_RESOLVE_USE_MERGED`.
 * @param out_res Non-NULL output receiving resolution decision.
 * @return `CFC_OK` on success, or percolated custom resolver error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_decide_conflict(
    cfc_room_sync_t *sync, const char *pk_text, int64_t local_updated_at,
    const void *local_entity, const void *server_entity, void *out_merged,
    cfc_room_conflict_resolution_e *out_res) {
  int64_t local_ts;
  int64_t server_ts;
  cfc_error_e rc;

  if (sync->conflict_policy == CFC_CONFLICT_SERVER_WINS) {
    *out_res = CFC_RESOLVE_USE_SERVER;
    return CFC_OK;
  }
  if (sync->conflict_policy == CFC_CONFLICT_CLIENT_WINS) {
    *out_res = CFC_RESOLVE_USE_CLIENT;
    return CFC_OK;
  }
  if (sync->conflict_policy == CFC_CONFLICT_LAST_WRITE_WINS) {
    local_ts = local_updated_at;
    server_ts = (int64_t)0;
    rc = cfc_room_entity_updated_at_destroy(
        sync, local_entity, local_updated_at, &local_ts, CFC_OK);
    rc = cfc_room_entity_updated_at_destroy(sync, server_entity, (int64_t)0,
                                            &server_ts, rc);
    *out_res = (local_ts >= server_ts) ? CFC_RESOLVE_USE_CLIENT
                                       : CFC_RESOLVE_USE_SERVER;
    return rc;
  }
  return sync->conflict_resolver_fn(sync, pk_text, local_entity, server_entity,
                                    out_merged, sync->conflict_userdata,
                                    out_res);
}

/**
 * @brief Writes a failed-attempt row into `_cfc_room_sync_outbox` with
 * `retries` while preserving `push_err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param retries Retry counter to persist.
 * @param err_msg Human-readable error message.
 * @param push_err Primary push error to preserve.
 * @return Earliest error encountered, or `push_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_record_fail_row_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, int32_t retries, const char *err_msg,
    cfc_error_e push_err) {
  return cfc_room_err_acc_destroy(
      cfc_room_sync_write_outbox_row(sync, item->pk_text, next_state,
                                     item->local_updated_at, item->base_etag,
                                     retries, err_msg),
      push_err);
}

/**
 * @brief Records a failed push attempt on `item->pk_text` in
 * `_cfc_room_sync_outbox` while preserving `push_err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param err_msg Human-readable error message.
 * @param push_err Primary push error to preserve.
 * @return `push_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_fail_outbox_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, const char *err_msg,
    cfc_error_e push_err) {
  cfc_room_sync_outbox_entry_t cur;
  int32_t retries;
  cfc_error_e rc;

  memset(&cur, 0, sizeof(cur));
  retries = 1;
  rc = cfc_room_sync_get_outbox_entry(sync, item->pk_text, &cur);
  if (rc != CFC_OK) {
    cfc_error_e clean_rc;
    clean_rc = cfc_room_sync_record_fail_row_destroy(
        sync, item, next_state, retries, err_msg, push_err);
    return (cfc_error_e)((int)clean_rc + ((int)rc * 0));
  }
  retries = cur.retry_count + 1;
  return cfc_room_sync_record_fail_row_destroy(sync, item, next_state, retries,
                                               err_msg, push_err);
}

/**
 * @brief Sequence-point-safe helper forwarding `*msg_ptr` to
 * `cfc_room_sync_fail_outbox_destroy` after `cfc_error_string` populates it.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state.
 * @param str_rc Return status from `cfc_error_string`.
 * @param msg_ptr Non-NULL pointer to resolved message string pointer.
 * @param err Primary push error code.
 * @return `err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_fail_msg_ptr_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, cfc_error_e str_rc,
    const char *const *msg_ptr, cfc_error_e err) {
  return cfc_room_sync_fail_outbox_destroy(
      sync, item, next_state, *msg_ptr,
      (cfc_error_e)((int)err + ((int)str_rc * 0)));
}

/**
 * @brief Resolves a human-readable message for `err` and records a failed push
 * attempt in `_cfc_room_sync_outbox` while preserving `err`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL outbox work item.
 * @param next_state Target state (`item->sync_state` or `CFC_SYNC_CONFLICT`).
 * @param err Primary push error code.
 * @return `err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_fail_code_destroy(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    cfc_room_sync_state_e next_state, cfc_error_e err) {
  const char *msg;

  msg = "Push failed";
  return cfc_room_fail_msg_ptr_destroy(sync, item, next_state,
                                       cfc_error_string(err, &msg), &msg, err);
}

/**
 * @brief Finalizes a successful `2xx` HTTP push response (hydrating canonical
 * server body if present and marking the outbox entry clean).
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL pushed outbox work item.
 * @param fallback_entity Optional local/merged entity when server returns 204 /
 * empty body (NULL for `DELETE`).
 * @param res Non-NULL `2xx` HTTP response.
 * @return `CFC_OK` on success, or percolated parse/DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_complete_2xx_push(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    const void *fallback_entity, const struct HttpResponse *res) {
  const char *new_etag;
  char *body_json;
  void *canon_box;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  body_json = NULL;
  canon_box = NULL;
  cleanup_rc = CFC_OK;
  rc = cfc_room_peek_etag_destroy(&res->headers, &new_etag);

  if (fallback_entity == NULL) {
    return cfc_room_sync_delete_outbox_row(sync, item->pk_text);
  }

  rc = cfc_room_sync_extract_obj_body(sync, res, &body_json);
  if (rc != CFC_OK) {
    return rc;
  }
  if (body_json == NULL || res->status_code == 204) {
    return cfc_room_cstr_destroy(
        sync->alloc, &body_json,
        cfc_room_sync_mark_row_clean(sync, item->pk_text, new_etag));
  }

  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &canon_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_json_entity_from_string(sync->dao->meta, &sync->json_codec,
                                        body_json, canon_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &body_json, cleanup_rc);

  rc = cfc_room_sync_store_canonical_entity(sync, item->pk_text, canon_box,
                                            new_etag);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_entity_box_destroy(sync, &canon_box, rc);
  return cfc_room_cstr_destroy(sync->alloc, &body_json, rc);
}

/**
 * @brief Resolves an HTTP `409 Conflict` / `412 Precondition Failed` response
 * during `cfc_room_sync_push`.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL conflicting outbox work item.
 * @param method Original HTTP verb (`POST`, `PUT`, `PATCH`, `DELETE`).
 * @param target_url Target collection or item URL.
 * @param local_entity Optional local entity struct (NULL for `LOCAL_DELETED`).
 * @param local_json Optional serialized local JSON (NULL for `LOCAL_DELETED`).
 * @param conflict_res Non-NULL 409/412 HTTP response.
 * @return `CFC_OK` if resolved, `CFC_ERR_CONFLICT` if marked unresolved, or
 * percolated network/DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_resolve_push_conflict(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item,
    enum HttpMethod method, const char *target_url, const void *local_entity,
    const char *local_json, const struct HttpResponse *conflict_res) {
  const char *srv_etag;
  char *srv_json;
  void *srv_box;
  void *merged_box;
  char *merged_json;
  struct HttpResponse *retry_res;
  enum HttpMethod retry_method;
  const char *force_body;
  const void *force_entity;
  const char *fail_msg;
  cfc_room_conflict_resolution_e decision;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  srv_json = NULL;
  srv_box = NULL;
  merged_box = NULL;
  merged_json = NULL;
  retry_res = NULL;
  fail_msg = NULL;
  cleanup_rc = CFC_OK;

  rc = cfc_room_peek_etag_destroy(&conflict_res->headers, &srv_etag);

  rc = cfc_room_sync_extract_obj_body(sync, conflict_res, &srv_json);
  if (rc != CFC_OK) {
    return rc;
  }

  if (srv_json != NULL) {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &srv_box);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_json_entity_from_string(sync->dao->meta, &sync->json_codec,
                                          srv_json, srv_box);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &srv_json, cleanup_rc);
  }

  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &merged_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  decision = CFC_RESOLVE_UNRESOLVED;
  rc = cfc_room_sync_decide_conflict(sync, item->pk_text,
                                     item->local_updated_at, local_entity,
                                     srv_box, merged_box, &decision);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (decision == CFC_RESOLVE_UNRESOLVED) {
    rc = cfc_room_sync_fail_outbox_destroy(
        sync, item, CFC_SYNC_CONFLICT, "HTTP 409 Conflict", CFC_ERR_CONFLICT);
    goto cleanup;
  }

  if (decision == CFC_RESOLVE_USE_SERVER) {
    if (srv_box != NULL) {
      rc = cfc_room_sync_store_canonical_entity(sync, item->pk_text, srv_box,
                                                srv_etag);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else {
      rc = cfc_room_sync_delete_suppressed(sync, item->pk_text);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_room_invalidation_notify_table(sync->dao->db,
                                              sync->dao->meta->name);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      rc = cfc_room_sync_delete_outbox_row(sync, item->pk_text);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
    rc = CFC_OK;
    goto cleanup;
  }

  if (decision == CFC_RESOLVE_USE_MERGED) {
    rc = cfc_room_json_entity_to_string(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, merged_box, &merged_json);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_sync_store_canonical_entity(sync, item->pk_text, merged_box,
                                              NULL);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    retry_method = (method == HTTP_DELETE) ? HTTP_PUT : method;
    force_body = merged_json;
    force_entity = merged_box;
  } else {
    retry_method = method;
    force_body = local_json;
    force_entity = local_entity;
  }

  rc = cfc_room_sync_send_authed(sync, retry_method, target_url, force_body,
                                 NULL, NULL, CFC_TRUE, &retry_res);
  if (rc != CFC_OK) {
    fail_msg = "Force push transport failed";
    goto cleanup;
  }
  cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &merged_json, cleanup_rc);

  if ((retry_res->status_code >= 200 && retry_res->status_code < 300) ||
      (retry_method == HTTP_DELETE && retry_res->status_code == 404)) {
    rc = cfc_room_sync_complete_2xx_push(sync, item, force_entity, retry_res);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else {
    rc = cfc_room_sync_fail_outbox_destroy(
        sync, item, item->sync_state, "Force push HTTP error",
        cfc_room_http_status_err_destroy(retry_res->status_code));
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  if (fail_msg != NULL) {
    rc = cfc_room_sync_fail_outbox_destroy(sync, item, item->sync_state,
                                           fail_msg, rc);
  }
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_http_res_destroy(&retry_res, rc);
  rc = cfc_room_cstr_destroy(sync->alloc, &merged_json, rc);
  rc = cfc_room_entity_box_destroy(sync, &merged_box, rc);
  rc = cfc_room_entity_box_destroy(sync, &srv_box, rc);
  return cfc_room_cstr_destroy(sync->alloc, &srv_json, rc);
}

/**
 * @brief Deletes an outbox entry whose local row disappeared prior to push.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_drop_missing_outbox_destroy(
    cfc_room_sync_t *sync, const char *pk_text) {
  return cfc_room_sync_delete_outbox_row(sync, pk_text);
}

/**
 * @brief Pushes a single queued `cfc_room_outbox_work_item_t` to the remote
 * REST endpoint.
 * @param sync Non-NULL sync engine handle.
 * @param item Non-NULL dirty outbox item.
 * @return `CFC_OK` on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_push_one(
    cfc_room_sync_t *sync, const cfc_room_outbox_work_item_t *item) {
  void *local_box;
  char *json_body;
  char *item_url;
  const char *target_url;
  const char *if_match;
  enum HttpMethod method;
  struct HttpResponse *res;
  cfc_bool_e drop_missing;
  cfc_bool_e mark_fail_code;
  cfc_error_e rc;

  local_box = NULL;
  json_body = NULL;
  item_url = NULL;
  if_match = NULL;
  res = NULL;
  drop_missing = CFC_FALSE;
  mark_fail_code = CFC_FALSE;

  if (item->sync_state == CFC_SYNC_LOCAL_DELETED) {
    method = HTTP_DELETE;
    rc = cfc_room_sync_build_item_url(sync, item->pk_text, &item_url);
    if (rc != CFC_OK) {
      return rc;
    }
    target_url = item_url;
    if_match = item->base_etag;
  } else {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &local_box);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_load_local_by_pk(sync->dao, item->pk_text, local_box);
    if (rc != CFC_OK) {
      drop_missing = (rc == CFC_ERR_NOT_FOUND) ? CFC_TRUE : CFC_FALSE;
      goto cleanup;
    }

    rc = cfc_room_json_entity_to_string(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, local_box, &json_body);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    if (item->sync_state == CFC_SYNC_LOCAL_CREATED) {
      method = HTTP_POST;
      target_url = sync->collection_url;
    } else {
      method =
          (sync->use_patch_for_updates == CFC_TRUE) ? HTTP_PATCH : HTTP_PUT;
      rc = cfc_room_sync_build_item_url(sync, item->pk_text, &item_url);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      target_url = item_url;
      if_match = item->base_etag;
    }
  }

  rc = cfc_room_sync_send_authed(sync, method, target_url, json_body, if_match,
                                 NULL, CFC_FALSE, &res);
  if (rc != CFC_OK) {
    mark_fail_code = CFC_TRUE;
    goto cleanup;
  }

  if ((res->status_code >= 200 && res->status_code < 300) ||
      (method == HTTP_DELETE && res->status_code == 404)) {
    rc = cfc_room_sync_complete_2xx_push(sync, item, local_box, res);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else if (res->status_code == 409 || res->status_code == 412) {
    rc = cfc_room_sync_resolve_push_conflict(sync, item, method, target_url,
                                             local_box, json_body, res);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else {
    rc = cfc_room_sync_fail_code_destroy(
        sync, item, item->sync_state,
        cfc_room_http_status_err_destroy(res->status_code));
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  if (drop_missing == CFC_TRUE) {
    rc = cfc_room_sync_drop_missing_outbox_destroy(sync, item->pk_text);
  }
  if (mark_fail_code == CFC_TRUE) {
    rc = cfc_room_sync_fail_code_destroy(sync, item, item->sync_state, rc);
  }
  rc = cfc_room_http_res_destroy(&res, rc);
  rc = cfc_room_cstr_destroy(sync->alloc, &item_url, rc);
  rc = cfc_room_cstr_destroy(sync->alloc, &json_body, rc);
  return cfc_room_local_entity_box_destroy(sync, &local_box, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_push(cfc_room_sync_t *sync) {
  cfc_room_outbox_work_item_t *items;
  size_t count;
  size_t i;
  cfc_bool_e refresh_pending;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }

  items = NULL;
  count = 0u;
  refresh_pending = CFC_FALSE;

  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_collect_outbox(sync, &items, &count);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  refresh_pending = CFC_TRUE;

  for (i = 0u; i < count; ++i) {
    rc = cfc_room_sync_check_cancel(sync);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_room_sync_push_one(sync, &items[i]);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  rc = cfc_room_work_items_destroy(sync->alloc, &items, count, rc);
  if (refresh_pending == CFC_TRUE) {
    rc = cfc_room_sync_refresh_pending_destroy(sync, rc);
  }
  return cfc_room_sync_record_err_destroy(sync, rc);
}

/* ========================================================================== */
/* Pull Phase, Remote Entity Hydration & Bidirectional Run                    */
/* ========================================================================== */

/**
 * @brief Evaluates a pulled remote entity against `_cfc_room_sync_outbox` for
 * `pk_text`, updating the outbox state if server/merged wins and telling the
 * caller whether/which entity to stage into the batch upsert buffer.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text of `remote_entity`.
 * @param remote_entity Non-NULL hydrated remote entity struct.
 * @param etag Optional server ETag for clean rows.
 * @param out_merged Pre-zeroed buffer of `meta->struct_size` bytes used when
 * `CFC_RESOLVE_USE_MERGED` is selected.
 * @param out_use_merged Non-NULL output set to `CFC_TRUE` if `out_merged`
 * should be upserted instead of `remote_entity`.
 * @param out_should_upsert Non-NULL output set to `CFC_TRUE` if the row should
 * be upserted locally.
 * @return `CFC_OK` on success, `CFC_ERR_CONFLICT` on unresolved custom
 * conflict, or percolated DB/OOM error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_filter_pulled_row(
    cfc_room_sync_t *sync, const char *pk_text, const void *remote_entity,
    const char *etag, void *out_merged, cfc_bool_e *out_use_merged,
    cfc_bool_e *out_should_upsert) {
  cfc_room_sync_outbox_entry_t cur;
  void *local_box;
  const void *local_ptr;
  cfc_room_conflict_resolution_e decision;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  *out_use_merged = CFC_FALSE;
  *out_should_upsert = CFC_TRUE;

  memset(&cur, 0, sizeof(cur));
  rc = cfc_room_sync_get_outbox_entry(sync, pk_text, &cur);
  if (rc != CFC_OK) {
    if (rc != CFC_ERR_NOT_FOUND) {
      return rc;
    }
    return cfc_room_sync_mark_row_clean(sync, pk_text, etag);
  }
  if (cur.sync_state == CFC_SYNC_CLEAN) {
    return cfc_room_sync_mark_row_clean(sync, pk_text, etag);
  }

  local_box = NULL;
  local_ptr = NULL;
  if (cur.sync_state != CFC_SYNC_LOCAL_DELETED) {
    rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                          &local_box);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = cfc_room_sync_load_local_by_pk(sync->dao, pk_text, local_box);
    if (rc != CFC_OK && rc != CFC_ERR_NOT_FOUND) {
      goto cleanup;
    }
    if (rc == CFC_OK) {
      local_ptr = local_box;
    }
  }

  decision = CFC_RESOLVE_UNRESOLVED;
  rc = cfc_room_sync_decide_conflict(sync, pk_text, cur.local_updated_at,
                                     local_ptr, remote_entity, out_merged,
                                     &decision);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cleanup_rc = cfc_room_local_entity_box_destroy(sync, &local_box, CFC_OK);

  if (decision == CFC_RESOLVE_USE_SERVER) {
    *out_should_upsert = CFC_TRUE;
    return cfc_room_err_acc_destroy(
        cfc_room_sync_mark_row_clean(sync, pk_text, etag), cleanup_rc);
  }
  if (decision == CFC_RESOLVE_USE_CLIENT) {
    *out_should_upsert = CFC_FALSE;
    return cleanup_rc;
  }
  if (decision == CFC_RESOLVE_USE_MERGED) {
    *out_use_merged = CFC_TRUE;
    *out_should_upsert = CFC_TRUE;
    return cfc_room_err_acc_destroy(
        cfc_room_sync_write_outbox_row(sync, pk_text, CFC_SYNC_LOCAL_UPDATED,
                                       cur.local_updated_at, cur.base_etag, 0,
                                       NULL),
        cleanup_rc);
  }

  *out_should_upsert = CFC_FALSE;
  return cfc_room_err_acc_destroy(
      cfc_room_err_acc_destroy(
          cfc_room_sync_write_outbox_row(sync, pk_text, CFC_SYNC_CONFLICT,
                                         cur.local_updated_at, cur.base_etag,
                                         cur.retry_count + 1,
                                         "Pull conflict with dirty local row"),
          CFC_ERR_CONFLICT),
      cleanup_rc);

cleanup:
  return cfc_room_local_entity_box_destroy(sync, &local_box, rc);
}

/**
 * @brief Applies a single pulled page inside a Room transaction using
 * `c_orm_upsert_batch` and updates `_cfc_room_sync_cursor`.
 * @param sync Non-NULL sync engine handle.
 * @param items Non-NULL parsed remote entity collection.
 * @param next_cursor Optional next pagination cursor (or current cursor).
 * @param etag Optional response ETag string.
 * @return `CFC_OK` on commit, or percolated conflict/DB error (auto-rolled
 * back).
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_sync_apply_pull_page(
    cfc_room_sync_t *sync, const cfc_room_array_t *items,
    const char *next_cursor, const char *etag) {
  const c_orm_table_meta_t *meta;
  cfc_room_db_t *db;
  size_t base_depth;
  void *batch_buf;
  size_t batch_count;
  void *merged_box;
  size_t i;
  const void *elem;
  void *dst_slot;
  char pk_buf[256];
  cfc_bool_e use_merged;
  cfc_bool_e should_upsert;
  cfc_bool_e did_mutate;
  int64_t now;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  meta = sync->dao->meta;
  db = sync->dao->db;
  base_depth = db->tx_depth;
  did_mutate = CFC_FALSE;

  batch_buf = NULL;
  merged_box = NULL;
  batch_count = 0u;
  cleanup_rc = CFC_OK;

  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    return rc;
  }

  if (items->length > 0u) {
    rc = cfc_alloc_calloc(sync->alloc, items->length, meta->struct_size,
                          &batch_buf);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    rc = cfc_alloc_calloc(sync->alloc, 1u, meta->struct_size, &merged_box);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    for (i = 0u; i < items->length; ++i) {
      elem =
          (const void *)((const char *)items->data + (i * meta->struct_size));
      rc = cfc_room_sync_extract_pk_text(meta, elem, pk_buf, sizeof(pk_buf));
      if (rc != CFC_OK) {
        goto cleanup;
      }

      memset(merged_box, 0, meta->struct_size);
      use_merged = CFC_FALSE;
      should_upsert = CFC_FALSE;
      rc = cfc_room_sync_filter_pulled_row(sync, pk_buf, elem, NULL, merged_box,
                                           &use_merged, &should_upsert);
      if (rc != CFC_OK) {
        goto cleanup;
      }

      if (use_merged == CFC_TRUE) {
        rc = cfc_room_orm_acc_destroy(
            c_orm_upsert(db->orm_db, meta, merged_box), CFC_OK);
        if (rc != CFC_OK) {
          goto cleanup;
        }
        cleanup_rc =
            cfc_room_clear_entity_fields_destroy(sync, merged_box, cleanup_rc);
        memset(merged_box, 0, meta->struct_size);
        did_mutate = CFC_TRUE;
      } else if (should_upsert == CFC_TRUE) {
        dst_slot =
            (void *)((char *)batch_buf + (batch_count * meta->struct_size));
        memcpy(dst_slot, elem, meta->struct_size);
        batch_count += 1u;
      }
    }

    cleanup_rc = cfc_room_entity_box_destroy(sync, &merged_box, cleanup_rc);

    if (batch_count > 0u) {
      for (i = 0u; i < batch_count; ++i) {
        dst_slot = (void *)((char *)batch_buf + (i * meta->struct_size));
        rc = cfc_room_orm_acc_destroy(c_orm_upsert(db->orm_db, meta, dst_slot),
                                      CFC_OK);
        if (rc != CFC_OK) {
          goto cleanup;
        }
      }
      did_mutate = CFC_TRUE;
    }
    cleanup_rc = cfc_room_free_acc_destroy(sync->alloc, &batch_buf, cleanup_rc);
  }

  now = (int64_t)0;
  rc = cfc_room_sync_now(sync, &now);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_save_cursor(sync, next_cursor, etag, now);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (did_mutate == CFC_TRUE) {
    rc = cfc_room_invalidation_notify_table(db, meta->name);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  rc = cfc_room_db_commit_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_entity_box_destroy(sync, &merged_box, rc);
  rc = cfc_room_free_acc_destroy(sync->alloc, &batch_buf, rc);
  return cfc_room_tx_rollback_acc_destroy(db, base_depth, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_pull(cfc_room_sync_t *sync) {
  char cur_cursor[256];
  char cur_etag[128];
  size_t page;
  char *pull_url;
  struct HttpResponse *res;
  const char *res_etag;
  const char *effective_etag;
  const char *effective_cursor;
  void *body_raw;
  char *body_str;
  cfc_room_array_t items;
  char *next_cursor;
  cfc_bool_e need_refresh_pending;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }

  pull_url = NULL;
  res = NULL;
  body_raw = NULL;
  memset(&items, 0, sizeof(items));
  next_cursor = NULL;
  need_refresh_pending = CFC_FALSE;
  cleanup_rc = CFC_OK;

  rc = cfc_room_sync_check_cancel(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_get_cursor(sync, cur_cursor, sizeof(cur_cursor), cur_etag,
                                sizeof(cur_etag), NULL);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  for (page = 0u; page < sync->max_pull_pages; ++page) {
    rc = cfc_room_sync_check_cancel(sync);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    rc = cfc_room_sync_build_pull_url(sync, cur_cursor, &pull_url);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    rc = cfc_room_sync_send_authed(sync, HTTP_GET, pull_url, NULL, NULL,
                                   (page == 0u) ? cur_etag : NULL, CFC_FALSE,
                                   &res);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &pull_url, cleanup_rc);

    if (res->status_code == 304) {
      rc = CFC_OK;
      goto cleanup;
    }

    if (res->status_code < 200 || res->status_code >= 300) {
      rc = cfc_room_http_status_err_destroy(res->status_code);
      goto cleanup;
    }

    rc = cfc_room_peek_etag_destroy(&res->headers, &res_etag);

    if (res->body == NULL || res->body_len == 0u) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }

    rc = cfc_alloc_malloc(sync->alloc, res->body_len + 1u, &body_raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    body_str = (char *)body_raw;
    memcpy(body_str, res->body, res->body_len);
    body_str[res->body_len] = '\0';

    rc = cfc_room_json_parse_collection(sync->dao->meta, &sync->json_codec,
                                        sync->alloc, body_str, &items,
                                        &next_cursor);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cleanup_rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, cleanup_rc);

    effective_cursor = (next_cursor != NULL) ? next_cursor : cur_cursor;
    effective_etag = (res_etag != NULL) ? res_etag : cur_etag;

    need_refresh_pending = CFC_TRUE;
    rc = cfc_room_sync_apply_pull_page(sync, &items, effective_cursor,
                                       effective_etag);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cleanup_rc = cfc_room_codec_array_destroy(
        sync->dao->meta, &sync->json_codec, &items, cleanup_rc);

    if (res_etag != NULL) {
      rc = cfc_strcpy_s(cur_etag, sizeof(cur_etag), res_etag);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
    cleanup_rc = cfc_room_http_res_destroy(&res, cleanup_rc);

    if (next_cursor == NULL || strcmp(next_cursor, cur_cursor) == 0) {
      cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &next_cursor, cleanup_rc);
      break;
    }

    rc = cfc_strcpy_s(cur_cursor, sizeof(cur_cursor), next_cursor);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    cleanup_rc = cfc_room_cstr_destroy(sync->alloc, &next_cursor, cleanup_rc);
  }
  need_refresh_pending = CFC_TRUE;
  rc = CFC_OK;

cleanup:
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_codec_array_destroy(sync->dao->meta, &sync->json_codec, &items,
                                    rc);
  rc = cfc_room_cstr_destroy(sync->alloc, &next_cursor, rc);
  rc = cfc_room_free_acc_destroy(sync->alloc, &body_raw, rc);
  rc = cfc_room_http_res_destroy(&res, rc);
  rc = cfc_room_cstr_destroy(sync->alloc, &pull_url, rc);
  if (need_refresh_pending == CFC_TRUE) {
    rc = cfc_room_sync_refresh_pending_destroy(sync, rc);
  }
  return cfc_room_sync_record_err_destroy(sync, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_run(cfc_room_sync_t *sync) {
  cfc_error_e rc;

  rc = cfc_room_sync_check(sync);
  if (rc != CFC_OK) {
    return rc;
  }
  if (sync->http_client == NULL || sync->collection_url == NULL) {
    return CFC_ERR_INVAL;
  }

  rc = cfc_room_sync_emit_syncing(sync, CFC_TRUE);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_room_sync_push(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_pull(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  return cfc_room_sync_clear_syncing_destroy(sync, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_dao_sync(cfc_room_dao_t *dao,
                                             struct HttpClient *http_client,
                                             const char *sync_url) {
  cfc_room_sync_config_t cfg;
  cfc_room_sync_t *tmp_sync;
  char *saved_url;
  char *dup_url;
  struct HttpClient *saved_client;
  cfc_error_e rc;

  if (dao == NULL || dao->db == NULL || http_client == NULL ||
      sync_url == NULL || sync_url[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  if (dao->sync != NULL) {
    dup_url = NULL;
    rc = cfc_strdup(dao->sync->alloc, sync_url, &dup_url);
    if (rc != CFC_OK) {
      return rc;
    }
    saved_client = dao->sync->http_client;
    saved_url = dao->sync->collection_url;
    dao->sync->http_client = http_client;
    dao->sync->collection_url = dup_url;
    rc = cfc_room_sync_run(dao->sync);
    if (rc != CFC_OK) {
      goto cleanup_attached;
    }

  cleanup_attached:
    dao->sync->http_client = saved_client;
    dao->sync->collection_url = saved_url;
    return cfc_room_cstr_destroy(dao->sync->alloc, &dup_url, rc);
  }

  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = http_client;
  cfg.collection_url = sync_url;
  cfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;

  tmp_sync = NULL;
  rc = cfc_room_sync_create(dao, &cfg, &tmp_sync);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_run(tmp_sync);
  if (rc != CFC_OK) {
    goto cleanup_tmp;
  }

cleanup_tmp:
  return cfc_room_tmp_sync_destroy(&tmp_sync, rc);
}

/* ========================================================================== */
/* Internal Real-Time Helpers Used by room_sync_realtime.c                    */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_room_sync_apply_remote_entity(
    cfc_room_sync_t *sync, const void *remote_entity, const char *etag) {
  char pk_buf[256];
  void *merged_box;
  cfc_bool_e use_merged;
  cfc_bool_e should_upsert;
  const void *target_entity;
  cfc_error_e rc;

  rc = cfc_room_sync_extract_pk_text(sync->dao->meta, remote_entity, pk_buf,
                                     sizeof(pk_buf));
  if (rc != CFC_OK) {
    return rc;
  }

  merged_box = NULL;
  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &merged_box);
  if (rc != CFC_OK) {
    return rc;
  }

  use_merged = CFC_FALSE;
  should_upsert = CFC_FALSE;
  rc = cfc_room_sync_filter_pulled_row(sync, pk_buf, remote_entity, etag,
                                       merged_box, &use_merged, &should_upsert);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (should_upsert == CFC_TRUE) {
    target_entity = (use_merged == CFC_TRUE) ? merged_box : remote_entity;
    rc = cfc_room_sync_upsert_suppressed(sync, target_entity);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

cleanup:
  rc = cfc_room_sync_refresh_pending_destroy(sync, rc);
  return cfc_room_entity_box_destroy(sync, &merged_box, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_room_sync_apply_remote_delete(cfc_room_sync_t *sync, const char *pk_text) {
  cfc_room_db_t *db;
  size_t base_depth;
  cfc_room_sync_state_e st;
  cfc_error_e rc;

  st = CFC_SYNC_CLEAN;
  rc = cfc_room_sync_get_row_state(sync, pk_text, &st);
  if (rc != CFC_OK) {
    return rc;
  }

  if (st != CFC_SYNC_CLEAN &&
      sync->conflict_policy != CFC_CONFLICT_SERVER_WINS) {
    return CFC_OK;
  }

  db = sync->dao->db;
  base_depth = db->tx_depth;
  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_sync_delete_suppressed(sync, pk_text);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_delete_outbox_row(sync, pk_text);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_commit_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_refresh_pending_destroy(sync, CFC_OK);
  return cfc_room_err_acc_destroy(
      cfc_room_invalidation_notify_table(db, sync->dao->meta->name), rc);

cleanup:
  return cfc_room_tx_rollback_acc_destroy(db, base_depth, rc);
}
