/**
 * @file room_sync_json.c
 * @brief cdd-c C struct <-> JSON serialization, deserialization, RFC 7396
 * Merge-Patch delta hydration, and bare-array / cursor-envelope collection
 * parsing for Room offline-first sync.
 */

/* clang-format off */
#include <string.h>
#include "c_cdd/json_dom.h"
#include "c_cdd/reflect.h"
#include "c_orm_api.h"
#include "cfc/string_safe.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Maps a `cdd_c_error_t` code to `cfc_error_e`.
 * @param cdd_err Status code returned by `cdd-c`.
 * @return `CFC_OK` on `CDD_C_SUCCESS`, `CFC_ERR_NOMEM` on allocation failure,
 * or `CFC_ERR_PARSE` otherwise.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_cdd_err_map(cdd_c_error_t cdd_err) {
  if (cdd_err == CDD_C_SUCCESS) {
    return CFC_OK;
  }
  if (cdd_err == CDD_C_ERROR_MEMORY) {
    return CFC_ERR_NOMEM;
  }
  return CFC_ERR_PARSE;
}

/**
 * @brief Frees a `cdd-c` `JSON_Value` tree while preserving `prev_err`.
 * @param val `JSON_Value` tree root to free (safe if NULL).
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_json_val_destroy(JSON_Value *val, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err + ((int)cdd_json_value_free(val) * 0));
}

/**
 * @brief Frees a `cdd-c` serialized JSON heap string while preserving
 * `prev_err`.
 * @param str Heap string returned by `cdd_json_serialize_to_string` or
 * `cdd_reflect_to_json`.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_json_raw_str_destroy(char *str, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err +
                       ((int)cdd_json_free_serialized_string(str) * 0));
}

/**
 * @brief Frees a `cdd_c_variant_t` payload while preserving `prev_err`.
 * @param var Non-NULL variant pointer to release.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_variant_destroy(cdd_c_variant_t *var, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err + ((int)cdd_c_variant_free(var) * 0));
}

/**
 * @brief Looks up an optional key in `jobj` without raising an error when
 * absent (`*out_val` becomes NULL if absent).
 * @param jobj Non-NULL `JSON_Object` to inspect.
 * @param key Non-NULL key string.
 * @param out_val Non-NULL output receiving `JSON_Value *` or NULL.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_json_peek_destroy(
    const JSON_Object *jobj, const char *key, JSON_Value **out_val) {
  *out_val = NULL;
  return (
      cfc_error_e)((int)CFC_OK +
                   ((int)cdd_json_object_get_value(jobj, key, out_val) * 0));
}

/**
 * @brief Frees a string produced by `codec->to_json_fn` using either
 * `codec->free_json_fn` or `cfc_free_ptr` while preserving `prev_err`.
 * @param codec Non-NULL codec descriptor.
 * @param str Heap string returned by `codec->to_json_fn`.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_codec_str_destroy(
    const cfc_room_json_codec_t *codec, char *str, cfc_error_e prev_err) {
  if (codec->free_json_fn != NULL) {
    return cfc_room_err_acc_destroy(codec->free_json_fn(str, codec->userdata),
                                    prev_err);
  }
  return cfc_room_err_acc_destroy(cfc_free_ptr(str), prev_err);
}

/**
 * @brief Releases reflected heap fields on `obj` using `ti` while preserving
 * `prev_err`.
 * @param obj Non-NULL mutable struct buffer.
 * @param ti Non-NULL reflection type descriptor.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_reflect_cleanup_destroy(
    void *obj, const struct cdd_type_info *ti, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err +
                       ((int)cdd_reflect_struct_cleanup(obj, ti) * 0));
}

/**
 * @brief Serializes a `cdd-c` `JSON_Value` tree into `*out_str`.
 * @param val Non-NULL `JSON_Value` root.
 * @param out_str Non-NULL output receiving serialized heap string.
 * @return `CFC_OK` on success, or mapped `cfc_error_e`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_json_serialize_val(const JSON_Value *val, char **out_str) {
  return cfc_room_cdd_err_map(cdd_json_serialize_to_string(val, out_str));
}

CFC_NO_DISCARD cfc_error_e cfc_room_codec_entity_fields_destroy(
    const c_orm_table_meta_t *meta, const struct cdd_type_info *reflect_type,
    void *entity, cfc_error_e prev_err) {
  cfc_error_e err;

  err = prev_err;
  if (entity != NULL && reflect_type != NULL) {
    err = cfc_room_reflect_cleanup_destroy(entity, reflect_type, err);
  }
  return cfc_room_err_acc_destroy(cfc_room_entity_free_fields(meta, entity),
                                  err);
}

CFC_NO_DISCARD cfc_error_e cfc_room_codec_array_destroy(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    cfc_room_array_t *arr, cfc_error_e prev_err) {
  size_t i;
  void *elem;
  cfc_error_e err;

  err = prev_err;
  if (codec != NULL && codec->reflect_type != NULL) {
    for (i = 0u; i < arr->length; ++i) {
      elem = (void *)((char *)arr->data + (i * meta->struct_size));
      err = cfc_room_reflect_cleanup_destroy(elem, codec->reflect_type, err);
    }
  }
  return cfc_room_err_acc_destroy(cfc_room_array_free(meta, arr), err);
}

/**
 * @brief Frees `*cursor_ptr` when `cursor_ptr != NULL && *cursor_ptr != NULL`
 * while preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param cursor_ptr Optional address of cursor string pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_opt_cursor_destroy(
    const cfc_allocator_t *alloc, char **cursor_ptr, cfc_error_e prev_err) {
  void *raw;

  if (cursor_ptr == NULL || *cursor_ptr == NULL) {
    return prev_err;
  }
  raw = (void *)(*cursor_ptr);
  *cursor_ptr = NULL;
  return cfc_room_free_acc_destroy(alloc, &raw, prev_err);
}

/**
 * @brief Writes a `cdd_c_variant_t` column payload into `jobj`.
 * @param col Non-NULL column descriptor.
 * @param var Non-NULL variant payload.
 * @param jobj Non-NULL target `JSON_Object`.
 * @return CFC_OK on success, or mapped error code.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_json_set_variant_field(const c_orm_column_meta_t *col,
                                const cdd_c_variant_t *var, JSON_Object *jobj) {
  if (var->type == CDD_C_VARIANT_TYPE_NULL) {
    return cfc_room_cdd_err_map(cdd_json_object_set_null(jobj, col->name));
  }
  if (col->type == C_ORM_TYPE_BOOL) {
    return cfc_room_cdd_err_map(cdd_json_object_set_boolean(
        jobj, col->name, (var->value.i_val != 0) ? 1 : 0));
  }
  if (var->type == CDD_C_VARIANT_TYPE_INT) {
    return cfc_room_cdd_err_map(
        cdd_json_object_set_int64(jobj, col->name, (int64_t)var->value.i_val));
  }
  if (var->type == CDD_C_VARIANT_TYPE_FLOAT) {
    return cfc_room_cdd_err_map(
        cdd_json_object_set_number(jobj, col->name, var->value.f_val));
  }
  if (var->type == CDD_C_VARIANT_TYPE_STRING) {
    return cfc_room_cdd_err_map(
        cdd_json_object_set_string(jobj, col->name, var->value.s_val));
  }
  return CFC_ERR_UNSUPPORTED;
}

/**
 * @brief Serializes a single `c_orm_column_meta_t` field value into `jobj`.
 * @param meta Non-NULL entity table metadata.
 * @param entity Non-NULL entity struct pointer.
 * @param col Non-NULL column descriptor.
 * @param jobj Non-NULL target `JSON_Object`.
 * @return CFC_OK on success, or mapped error code.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_json_put_meta_column(
    const c_orm_table_meta_t *meta, const void *entity,
    const c_orm_column_meta_t *col, JSON_Object *jobj) {
  cdd_c_variant_t var;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;
  cfc_error_e rc;

  memset(&var, 0, sizeof(var));
  orm_rc = c_orm_get_field_value(meta, entity, col->name, &var);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }

  rc = cfc_room_json_set_variant_field(col, &var, jobj);
  if (rc != CFC_OK) {
    return cfc_room_variant_destroy(&var, rc);
  }
  return cfc_room_variant_destroy(&var, CFC_OK);
}

CFC_NO_DISCARD cfc_error_e cfc_room_json_entity_to_string(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const cfc_allocator_t *alloc, const void *entity, char **out_json) {
  char *raw_json;
  JSON_Value *root;
  size_t i;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (out_json == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_json = NULL;
  if (entity == NULL) {
    return CFC_ERR_INVAL;
  }

  if (codec != NULL && codec->to_json_fn != NULL) {
    raw_json = NULL;
    rc = codec->to_json_fn(entity, codec->userdata, &raw_json);
    if (rc != CFC_OK) {
      return rc;
    }
    if (raw_json == NULL) {
      return CFC_ERR_PARSE;
    }
    return cfc_room_codec_str_destroy(codec, raw_json,
                                      cfc_strdup(alloc, raw_json, out_json));
  }

  if (codec != NULL && codec->reflect_type != NULL) {
    raw_json = NULL;
    cdd_rc = cdd_reflect_to_json(entity, codec->reflect_type, &raw_json);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_room_cdd_err_map(cdd_rc);
    }
    return cfc_room_json_raw_str_destroy(raw_json,
                                         cfc_strdup(alloc, raw_json, out_json));
  }

  if (meta == NULL || meta->columns == NULL || meta->num_columns == 0u) {
    return CFC_ERR_INVAL;
  }

  root = NULL;
  raw_json = NULL;
  cdd_rc = cdd_json_value_init_object(&root);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_room_cdd_err_map(cdd_rc);
  }

  for (i = 0u; i < meta->num_columns; ++i) {
    rc = cfc_room_json_put_meta_column(meta, entity, &meta->columns[i],
                                       root->object_val);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  rc = cfc_room_json_serialize_val(root, &raw_json);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_strdup(alloc, raw_json, out_json);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_json_raw_str_destroy(raw_json, rc);
  return cfc_room_json_val_destroy(root, rc);
}

/**
 * @brief Applies a single parsed `JSON_Value` onto `out_entity` for `col`.
 * @param meta Non-NULL entity table metadata.
 * @param col Non-NULL target column metadata.
 * @param val Non-NULL parsed JSON value for `col->name`.
 * @param out_entity Non-NULL mutable entity struct.
 * @return CFC_OK on success, or CFC_ERR_PARSE / CFC_ERR_UNSUPPORTED / OOM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_json_apply_meta_column(
    const c_orm_table_meta_t *meta, const c_orm_column_meta_t *col,
    const JSON_Value *val, void *out_entity) {
  cdd_c_variant_t var;
  int64_t i64_val;
  cdd_c_error_t cdd_rc;
  c_orm_error_t orm_rc;
  cfc_error_e tmp;

  memset(&var, 0, sizeof(var));
  if (val->type == JSONNull) {
    if (!col->is_nullable && col->type != C_ORM_TYPE_STRING &&
        col->type != C_ORM_TYPE_CHAR_FIXED) {
      return CFC_ERR_PARSE;
    }
    var.type = CDD_C_VARIANT_TYPE_NULL;
  } else if (col->type == C_ORM_TYPE_INT32 || col->type == C_ORM_TYPE_INT64) {
    if (val->type != JSONNumber) {
      return CFC_ERR_PARSE;
    }
    i64_val = (int64_t)0;
    cdd_rc = cdd_json_value_get_int64(val, &i64_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_room_cdd_err_map(cdd_rc);
    }
    var.type = CDD_C_VARIANT_TYPE_INT;
    var.value.i_val = (c_orm_int64_t)i64_val;
  } else if (col->type == C_ORM_TYPE_FLOAT || col->type == C_ORM_TYPE_DOUBLE) {
    if (val->type != JSONNumber) {
      return CFC_ERR_PARSE;
    }
    var.type = CDD_C_VARIANT_TYPE_FLOAT;
    var.value.f_val = val->number_val;
  } else if (col->type == C_ORM_TYPE_BOOL) {
    if (val->type == JSONBoolean) {
      var.type = CDD_C_VARIANT_TYPE_INT;
      var.value.i_val = (val->boolean_val != 0) ? 1 : 0;
    } else if (val->type == JSONNumber) {
      i64_val = (int64_t)0;
      cdd_rc = cdd_json_value_get_int64(val, &i64_val);
      if (cdd_rc != CDD_C_SUCCESS) {
        return cfc_room_cdd_err_map(cdd_rc);
      }
      var.type = CDD_C_VARIANT_TYPE_INT;
      var.value.i_val = (i64_val != (int64_t)0) ? 1 : 0;
    } else {
      return CFC_ERR_PARSE;
    }
  } else if (col->type == C_ORM_TYPE_STRING ||
             col->type == C_ORM_TYPE_CHAR_FIXED) {
    if (val->type != JSONString) {
      return CFC_ERR_PARSE;
    }
    var.type = CDD_C_VARIANT_TYPE_STRING;
    var.value.s_val = val->string_val;
  } else {
    return CFC_ERR_UNSUPPORTED;
  }

  orm_rc = c_orm_set_field_value(meta, out_entity, col->name, &var);
  if (orm_rc != C_ORM_OK) {
    return cfc_room_orm_err_ex(orm_rc, &tmp);
  }
  return CFC_OK;
}

/**
 * @brief Rolls back heap-allocated columns `0 .. fail_idx - 1` that were
 * populated from `jobj` during a failed `cfc_room_json_entity_from_string`
 * hydration, leaving untouched columns intact.
 * @param meta Non-NULL table metadata descriptor.
 * @param jobj Non-NULL parsed `JSON_Object` node.
 * @param fail_idx Column index at which hydration failed.
 * @param out_entity Non-NULL mutable entity struct.
 * @param prev_err Primary hydration failure code.
 * @return Earliest error encountered (`prev_err`).
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_json_rollback_applied_cols_destroy(
    const c_orm_table_meta_t *meta, const JSON_Object *jobj, size_t fail_idx,
    void *out_entity, cfc_error_e prev_err) {
  size_t k;
  const c_orm_column_meta_t *col;
  JSON_Value *val;
  char *field_bytes;
  void *heap_ptr;
  cfc_error_e rc;

  rc = prev_err;
  for (k = 0u; k < fail_idx; ++k) {
    col = &meta->columns[k];
    if (col->type == C_ORM_TYPE_STRING ||
        (col->is_nullable && col->type != C_ORM_TYPE_CHAR_FIXED)) {
      rc = cfc_room_err_acc_destroy(
          cfc_room_json_peek_destroy(jobj, col->name, &val), rc);
      if (val != NULL) {
        field_bytes = (char *)out_entity + col->offset;
        memcpy(&heap_ptr, field_bytes, sizeof(void *));
        memset(field_bytes, 0, sizeof(void *));
        if (heap_ptr != NULL) {
          rc = cfc_room_orm_acc_destroy(c_orm_system_free(heap_ptr), rc);
        }
      }
    }
  }
  return rc;
}

/**
 * @brief Hydrates or delta-patches `out_entity` in-place from an already-parsed
 * `JSON_Object` node.
 * @param meta Table metadata describing `out_entity` (may be NULL when `codec`
 * supplies `from_json_fn` or `reflect_type`).
 * @param codec Optional JSON codec descriptor.
 * @param jobj Non-NULL parsed `JSON_Object` node.
 * @param rollback_on_err When `CFC_TRUE`, frees heap columns applied in this
 * call prior to a mid-object column error.
 * @param out_entity Non-NULL mutable entity struct.
 * @return CFC_OK on success, or percolated parse/OOM error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_json_hydrate_from_object(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const JSON_Object *jobj, cfc_bool_e rollback_on_err, void *out_entity) {
  char *sub_json;
  size_t i;
  JSON_Value *val;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (codec != NULL && codec->from_json_fn != NULL) {
    sub_json = NULL;
    cdd_rc = cdd_json_serialize_to_string(jobj->wrapping_value, &sub_json);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_room_cdd_err_map(cdd_rc);
    }
    return cfc_room_json_raw_str_destroy(
        sub_json, codec->from_json_fn(sub_json, codec->userdata, out_entity));
  }

  if (codec != NULL && codec->reflect_type != NULL) {
    cdd_rc = cdd_reflect_from_json_object((const void *)jobj,
                                          codec->reflect_type, out_entity);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_room_reflect_cleanup_destroy(out_entity, codec->reflect_type,
                                              cfc_room_cdd_err_map(cdd_rc));
    }
    return CFC_OK;
  }

  if (meta == NULL || meta->columns == NULL || meta->num_columns == 0u) {
    return CFC_ERR_INVAL;
  }

  for (i = 0u; i < meta->num_columns; ++i) {
    rc = cfc_room_json_peek_destroy(jobj, meta->columns[i].name, &val);
    if (val == NULL) {
      continue;
    }
    rc = cfc_room_json_apply_meta_column(meta, &meta->columns[i], val,
                                         out_entity);
    if (rc != CFC_OK) {
      if (rollback_on_err == CFC_TRUE) {
        return cfc_room_json_rollback_applied_cols_destroy(meta, jobj, i,
                                                           out_entity, rc);
      }
      return rc;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_json_entity_from_string(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const char *json_str, void *out_entity) {
  JSON_Value *root;
  cdd_c_error_t cdd_rc;

  if (json_str == NULL || out_entity == NULL) {
    return CFC_ERR_INVAL;
  }

  if (codec != NULL && codec->from_json_fn != NULL) {
    return codec->from_json_fn(json_str, codec->userdata, out_entity);
  }

  root = NULL;
  cdd_rc = cdd_json_parse_string(json_str, &root);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_room_cdd_err_map(cdd_rc);
  }
  if (root->type != JSONObject) {
    return cfc_room_json_val_destroy(root, CFC_ERR_PARSE);
  }
  return cfc_room_json_val_destroy(
      root, cfc_room_json_hydrate_from_object(meta, codec, root->object_val,
                                              CFC_TRUE, out_entity));
}

CFC_NO_DISCARD cfc_error_e cfc_room_json_entity_merge_patch(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    void *target_entity, const char *patch_json) {
  JSON_Value *root;
  cdd_c_error_t cdd_rc;

  if (target_entity == NULL || patch_json == NULL) {
    return CFC_ERR_INVAL;
  }
  if (codec != NULL && codec->reflect_type != NULL) {
    cdd_rc = cdd_reflect_apply_merge_patch(target_entity, codec->reflect_type,
                                           patch_json);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_room_cdd_err_map(cdd_rc);
    }
    return CFC_OK;
  }

  root = NULL;
  cdd_rc = cdd_json_parse_string(patch_json, &root);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_room_cdd_err_map(cdd_rc);
  }
  if (root->type != JSONObject) {
    return cfc_room_json_val_destroy(root, CFC_ERR_PARSE);
  }
  return cfc_room_json_val_destroy(
      root, cfc_room_json_hydrate_from_object(meta, NULL, root->object_val,
                                              CFC_FALSE, target_entity));
}

CFC_NO_DISCARD cfc_error_e cfc_room_json_parse_collection(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const cfc_allocator_t *alloc, const char *json_str,
    cfc_room_array_t *out_items, char **out_next_cursor) {
  JSON_Value *root;
  const JSON_Array *jarr;
  JSON_Value *items_val;
  JSON_Value *cursor_val;
  JSON_Value *elem_val;
  size_t i;
  void *elem_dst;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (out_next_cursor != NULL) {
    *out_next_cursor = NULL;
  }
  if (out_items == NULL) {
    return CFC_ERR_INVAL;
  }
  out_items->data = NULL;
  out_items->length = 0u;
  out_items->capacity = 0u;

  if (meta == NULL || meta->struct_size == 0u || json_str == NULL) {
    return CFC_ERR_INVAL;
  }

  root = NULL;
  cdd_rc = cdd_json_parse_string(json_str, &root);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_room_cdd_err_map(cdd_rc);
  }

  if (root->type == JSONArray) {
    jarr = root->array_val;
  } else if (root->type == JSONObject) {
    rc = cfc_room_json_peek_destroy(root->object_val, "items", &items_val);
    if (items_val == NULL || items_val->type != JSONArray) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    jarr = items_val->array_val;

    if (out_next_cursor != NULL) {
      rc = cfc_room_json_peek_destroy(root->object_val, "next_cursor",
                                      &cursor_val);
      if (cursor_val != NULL && cursor_val->type != JSONNull) {
        if (cursor_val->type != JSONString) {
          rc = CFC_ERR_PARSE;
          goto cleanup;
        }
        if (cursor_val->string_val[0] != '\0') {
          rc = cfc_strdup(alloc, cursor_val->string_val, out_next_cursor);
          if (rc != CFC_OK) {
            goto cleanup;
          }
        }
      }
    }
  } else {
    rc = CFC_ERR_PARSE;
    goto cleanup;
  }

  if (jarr->count == 0u) {
    return cfc_room_json_val_destroy(root, CFC_OK);
  }

  rc = cfc_room_orm_acc_destroy(
      c_orm_system_calloc(jarr->count, meta->struct_size, &out_items->data),
      CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  out_items->capacity = jarr->count;

  for (i = 0u; i < jarr->count; ++i) {
    elem_val = jarr->items[i];
    if (elem_val->type != JSONObject) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    elem_dst = (void *)((char *)out_items->data + (i * meta->struct_size));
    rc = cfc_room_json_hydrate_from_object(meta, codec, elem_val->object_val,
                                           CFC_TRUE, elem_dst);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    out_items->length = i + 1u;
  }

  return cfc_room_json_val_destroy(root, CFC_OK);

cleanup:
  rc = cfc_room_codec_array_destroy(meta, codec, out_items, rc);
  rc = cfc_room_opt_cursor_destroy(alloc, out_next_cursor, rc);
  return cfc_room_json_val_destroy(root, rc);
}
