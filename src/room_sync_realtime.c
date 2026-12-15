/**
 * @file room_sync_realtime.c
 * @brief Real-time Server-Sent Events (SSE) and WebSocket (WS) invalidation and
 * entity delta adapters bridging `c-abstract-http` streams to `cfc_room_sync_t`
 * and `InvalidationTracker`.
 */

/* clang-format off */
#include <string.h>
#include "c_cdd/json_dom.h"
#include "c_abstract_http/http_sse.h"
#include "c_abstract_http/http_ws.h"
#include "cfc/string_safe.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Frees a `cdd-c` `JSON_Value` tree while preserving `prev_err`.
 * @param val `JSON_Value` root to free.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_rt_json_destroy(JSON_Value *val, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err + ((int)cdd_json_value_free(val) * 0));
}

/**
 * @brief Frees a `cdd-c` serialized string `*str_ptr` and clears `*str_ptr`
 * while preserving `prev_err`.
 * @param str_ptr Non-NULL address of serialized heap string pointer.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_rt_str_destroy(char **str_ptr, cfc_error_e prev_err) {
  char *str;

  str = *str_ptr;
  *str_ptr = NULL;
  return (cfc_error_e)((int)prev_err +
                       ((int)cdd_json_free_serialized_string(str) * 0));
}

/**
 * @brief Serializes a `cdd-c` `JSON_Value` tree into `*out_str`.
 * @param val Non-NULL `JSON_Value` root.
 * @param out_str Non-NULL output receiving serialized heap string.
 * @return `CFC_OK` on success, `CFC_ERR_NOMEM`, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_rt_serialize_val(const JSON_Value *val, char **out_str) {
  cdd_c_error_t cdd_rc;

  cdd_rc = cdd_json_serialize_to_string(val, out_str);
  if (cdd_rc != CDD_C_SUCCESS) {
    return (cdd_rc == CDD_C_ERROR_MEMORY) ? CFC_ERR_NOMEM : CFC_ERR_PARSE;
  }
  return CFC_OK;
}

/**
 * @brief Looks up an optional key in `jobj` without raising an error when
 * absent (`*out_val` becomes NULL if absent).
 * @param jobj Non-NULL `JSON_Object` to inspect.
 * @param key Non-NULL key string.
 * @param out_val Non-NULL output receiving `JSON_Value *` or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_rt_peek_destroy(
    const JSON_Object *jobj, const char *key, JSON_Value **out_val) {
  *out_val = NULL;
  return (
      cfc_error_e)((int)CFC_OK +
                   ((int)cdd_json_object_get_value(jobj, key, out_val) * 0));
}

/**
 * @brief Frees hydrated entity columns/relations/reflected fields and frees
 * `*box_ptr` via `sync->alloc` while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param box_ptr Non-NULL address of entity buffer pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_rt_entity_destroy(
    const cfc_room_sync_t *sync, void **box_ptr, cfc_error_e prev_err) {
  void *box;

  box = *box_ptr;
  *box_ptr = NULL;
  return cfc_room_free_acc_destroy(
      sync->alloc, &box,
      cfc_room_codec_entity_fields_destroy(
          sync->dao->meta, sync->json_codec.reflect_type, box, prev_err));
}

/**
 * @brief Maps a `cfc_error_e` code to `c_abstract_http_error_t` for SSE/WS
 * stream callbacks.
 * @param err `cfc_error_e` status code.
 * @param is_ws `CFC_TRUE` to map parse errors to `WS_FRAMING`, `CFC_FALSE` for
 * `SSE_PARSE`.
 * @return Mapped `c_abstract_http_error_t`.
 */
static CFC_NO_DISCARD c_abstract_http_error_t
cfc_room_rt_to_http_err(cfc_error_e err, cfc_bool_e is_ws) {
  if (err == CFC_OK) {
    return C_ABSTRACT_HTTP_SUCCESS;
  }
  if (err == CFC_ERR_INVAL) {
    return C_ABSTRACT_HTTP_ERR_INVAL;
  }
  if (err == CFC_ERR_NOMEM) {
    return C_ABSTRACT_HTTP_ERR_NOMEM;
  }
  if (err == CFC_ERR_PARSE) {
    return (is_ws == CFC_TRUE) ? C_ABSTRACT_HTTP_ERR_WS_FRAMING
                               : C_ABSTRACT_HTTP_ERR_SSE_PARSE;
  }
  if (err == CFC_ERR_CANCELLED) {
    return C_ABSTRACT_HTTP_ERR_CANCELED;
  }
  return C_ABSTRACT_HTTP_ERR_IO;
}

/**
 * @brief Notifies `InvalidationTracker` for `table_name` and returns its
 * status directly for `cleanup:` percolation.
 * @param db Non-NULL Room database handle.
 * @param table_name Non-NULL table name string.
 * @return `CFC_OK` on success, or percolated tracker error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_rt_notify_tbl_destroy(cfc_room_db_t *db, const char *table_name) {
  return cfc_room_invalidation_notify_table(db, table_name);
}

/**
 * @brief Handles `"action": "upsert"` on an incoming real-time JSON object.
 * @param sync Non-NULL sync engine handle.
 * @param jobj Non-NULL root event `JSON_Object`.
 * @param entity_val Optional `"entity"` value node inside `jobj`.
 * @return `CFC_OK` on success, or percolated parse/OOM/DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_rt_handle_upsert(
    cfc_room_sync_t *sync, const JSON_Object *jobj, JSON_Value *entity_val) {
  JSON_Value *etag_val;
  const char *etag_str;
  char *sub_json;
  void *entity_box;
  cfc_error_e cleanup_rc;
  cfc_error_e rc;

  if (entity_val == NULL || entity_val->type != JSONObject) {
    return CFC_ERR_PARSE;
  }

  etag_str = NULL;
  rc = cfc_room_rt_peek_destroy(jobj, "etag", &etag_val);
  if (etag_val != NULL && etag_val->type != JSONNull) {
    if (etag_val->type != JSONString) {
      return CFC_ERR_PARSE;
    }
    etag_str = etag_val->string_val;
  }

  sub_json = NULL;
  entity_box = NULL;
  cleanup_rc = CFC_OK;
  rc = cfc_room_rt_serialize_val(entity_val, &sub_json);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_alloc_calloc(sync->alloc, 1u, sync->dao->meta->struct_size,
                        &entity_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_json_entity_from_string(sync->dao->meta, &sync->json_codec,
                                        sub_json, entity_box);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cleanup_rc = cfc_room_rt_str_destroy(&sub_json, cleanup_rc);
  rc = cfc_room_sync_apply_remote_entity(sync, entity_box, etag_str);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_err_acc_destroy(rc, cleanup_rc);
  rc = cfc_room_rt_entity_destroy(sync, &entity_box, rc);
  return cfc_room_rt_str_destroy(&sub_json, rc);
}

/**
 * @brief Formats a signed 64-bit integer primary key into base-10 ASCII and
 * applies a remote delete on `sync`.
 * @param sync Non-NULL sync engine handle.
 * @param val Signed 64-bit integer primary key.
 * @return `CFC_OK` on success, or percolated DB error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_rt_delete_i64(cfc_room_sync_t *sync,
                                                         int64_t val) {
  char dst[32];
  char rev[32];
  uint64_t uval;
  size_t pos;
  size_t rlen;

  pos = 0u;
  if (val < (int64_t)0) {
    dst[pos++] = '-';
    uval = (uint64_t)(-(val + (int64_t)1)) + (uint64_t)1u;
  } else {
    uval = (uint64_t)val;
  }
  rlen = 0u;
  do {
    rev[rlen++] = (char)('0' + (int)(uval % (uint64_t)10u));
    uval /= (uint64_t)10u;
  } while (uval > (uint64_t)0u);
  while (rlen > 0u) {
    rlen -= 1u;
    dst[pos++] = rev[rlen];
  }
  dst[pos] = '\0';
  return cfc_room_sync_apply_remote_delete(sync, dst);
}

/**
 * @brief Handles `"action": "delete"` on an incoming real-time JSON object.
 * @param sync Non-NULL sync engine handle.
 * @param jobj Non-NULL root event `JSON_Object`.
 * @return `CFC_OK` on success, or percolated parse/DB error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_rt_handle_delete(cfc_room_sync_t *sync, const JSON_Object *jobj) {
  JSON_Value *id_val;
  int64_t id_num;
  char pk_buf[256];
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  rc = cfc_room_rt_peek_destroy(jobj, "id", &id_val);
  if (id_val == NULL) {
    rc = cfc_room_rt_peek_destroy(jobj, "pk", &id_val);
    if (id_val == NULL) {
      return CFC_ERR_PARSE;
    }
  }

  if (id_val->type == JSONString) {
    if (id_val->string_val[0] == '\0') {
      return CFC_ERR_PARSE;
    }
    rc = cfc_strcpy_s(pk_buf, sizeof(pk_buf), id_val->string_val);
    if (rc != CFC_OK) {
      return rc;
    }
    return cfc_room_sync_apply_remote_delete(sync, pk_buf);
  }
  if (id_val->type == JSONNumber) {
    id_num = (int64_t)0;
    cdd_rc = cdd_json_value_get_int64(id_val, &id_num);
    if (cdd_rc != CDD_C_SUCCESS) {
      return (cfc_error_e)((int)CFC_ERR_PARSE + ((int)cdd_rc * 0));
    }
    return cfc_room_rt_delete_i64(sync, id_num);
  }
  return CFC_ERR_PARSE;
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_handle_realtime_json(
    cfc_room_sync_t *sync, const char *json_payload, size_t payload_len) {
  JSON_Value *root;
  const JSON_Object *jobj;
  JSON_Value *table_val;
  JSON_Value *action_val;
  JSON_Value *entity_val;
  const char *action_str;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (sync == NULL || sync->dao == NULL || sync->dao->db == NULL ||
      json_payload == NULL || payload_len == 0u) {
    return CFC_ERR_INVAL;
  }

  root = NULL;
  cdd_rc = cdd_json_parse_buffer(json_payload, payload_len, &root);
  if (cdd_rc != CDD_C_SUCCESS) {
    return (cdd_rc == CDD_C_ERROR_MEMORY) ? CFC_ERR_NOMEM : CFC_ERR_PARSE;
  }
  if (root->type != JSONObject) {
    rc = CFC_ERR_PARSE;
    goto cleanup;
  }
  jobj = root->object_val;

  rc = cfc_room_rt_peek_destroy(jobj, "action", &action_val);
  if (action_val != NULL && action_val->type != JSONString) {
    rc = CFC_ERR_PARSE;
    goto cleanup;
  }

  rc = cfc_room_rt_peek_destroy(jobj, "entity", &entity_val);

  action_str = (action_val != NULL)
                   ? action_val->string_val
                   : ((entity_val != NULL) ? "upsert" : "invalidate");

  rc = cfc_room_rt_peek_destroy(jobj, "table", &table_val);
  if (table_val != NULL) {
    if (table_val->type != JSONString || table_val->string_val[0] == '\0') {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    if (strcmp(table_val->string_val, sync->dao->meta->name) != 0) {
      if (strcmp(action_str, "invalidate") == 0) {
        rc = cfc_room_rt_notify_tbl_destroy(sync->dao->db,
                                            table_val->string_val);
      }
      goto cleanup;
    }
  }

  if (strcmp(action_str, "invalidate") == 0) {
    rc = cfc_room_rt_notify_tbl_destroy(sync->dao->db, sync->dao->meta->name);
    goto cleanup;
  }
  if (strcmp(action_str, "pull") == 0) {
    rc = cfc_room_sync_pull(sync);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    goto cleanup;
  }
  if (strcmp(action_str, "upsert") == 0) {
    rc = cfc_room_rt_handle_upsert(sync, jobj, entity_val);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    goto cleanup;
  }
  if (strcmp(action_str, "delete") == 0) {
    rc = cfc_room_rt_handle_delete(sync, jobj);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    goto cleanup;
  }

  rc = CFC_ERR_INVAL;

cleanup:
  return cfc_room_rt_json_destroy(root, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_handle_sse_event(
    cfc_room_sync_t *sync, const struct c_abstract_http_sse_event *ev) {
  if (sync == NULL || ev == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ev->data == NULL || ev->data_len == 0u) {
    return CFC_OK;
  }
  return cfc_room_sync_handle_realtime_json(sync, ev->data, ev->data_len);
}

CFC_NO_DISCARD cfc_error_e cfc_room_sync_handle_ws_event(
    cfc_room_sync_t *sync, const struct c_abstract_http_ws_event *ev) {
  if (sync == NULL || ev == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ev->opcode != C_ABSTRACT_HTTP_WS_OPCODE_TEXT || ev->payload == NULL ||
      ev->payload_len == 0u) {
    return CFC_OK;
  }
  return cfc_room_sync_handle_realtime_json(sync, (const char *)ev->payload,
                                            ev->payload_len);
}

CFC_NO_DISCARD c_abstract_http_error_t cfc_room_sync_sse_adapter_cb(
    const struct c_abstract_http_sse_event *ev, void *user_data) {
  return cfc_room_rt_to_http_err(
      cfc_room_sync_handle_sse_event((cfc_room_sync_t *)user_data, ev),
      CFC_FALSE);
}

CFC_NO_DISCARD c_abstract_http_error_t cfc_room_sync_ws_adapter_cb(
    const struct c_abstract_http_ws_event *ev, void *user_data) {
  return cfc_room_rt_to_http_err(
      cfc_room_sync_handle_ws_event((cfc_room_sync_t *)user_data, ev),
      CFC_TRUE);
}
