/**
 * @file preferences.c
 * @brief In-memory typed key-value datastore, lifecycle (`open`, `flush`,
 * `close`), and reactive `cfc_signal_t` key observation for
 * `cfc_preferences_t`.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "preferences_internal.h"
/* clang-format on */

/* ========================================================================== */
/* Error Accumulators & In-Memory Entry / Reactive Observer Management        */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_pref_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

CFC_NO_DISCARD cfc_error_e cfc_pref_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  void *raw;

  if (*ptr == NULL) {
    return prev_err;
  }
  raw = *ptr;
  *ptr = NULL;
  return cfc_pref_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Scrubs a NUL-terminated secret string in place while preserving
 * `prev_err`.
 * @param str Non-NULL NUL-terminated secret buffer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_scrub_str_destroy(char *str, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_secure_zero(str, strlen(str)), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_pref_clear_entry_val_destroy(
    const cfc_allocator_t *alloc, cfc_pref_entry_t *entry,
    cfc_error_e prev_err) {
  void *raw;
  cfc_error_e err;

  err = prev_err;
  if (entry->str_val != NULL) {
    if (entry->type == CFC_PREF_VAL_SECRET) {
      err = cfc_pref_scrub_str_destroy(entry->str_val, err);
    }
    raw = (void *)entry->str_val;
    entry->str_val = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  if (entry->blob_data != NULL) {
    raw = (void *)entry->blob_data;
    entry->blob_data = NULL;
    entry->blob_len = 0u;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  entry->blob_len = 0u;
  return err;
}

CFC_NO_DISCARD cfc_error_e
cfc_pref_find_entry_destroy(const cfc_preferences_t *prefs, const char *key,
                            const cfc_pref_entry_t **out_entry) {
  size_t i;

  *out_entry = NULL;
  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      *out_entry = &prefs->entries[i];
      return CFC_OK;
    }
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_pref_ensure_slot(cfc_preferences_t *prefs,
                                                const char *key,
                                                cfc_pref_entry_t **out_slot) {
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_key;
  cfc_error_e rc;

  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      *out_slot = &prefs->entries[i];
      return CFC_OK;
    }
  }

  if (prefs->count == prefs->cap) {
    new_cap = (prefs->cap == 0u) ? 8u : (prefs->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(prefs->alloc, prefs->entries,
                           new_cap * sizeof(cfc_pref_entry_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    prefs->entries = (cfc_pref_entry_t *)raw;
    prefs->cap = new_cap;
  }

  dup_key = NULL;
  rc = cfc_strdup(prefs->alloc, key, &dup_key);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&prefs->entries[prefs->count], 0, sizeof(cfc_pref_entry_t));
  prefs->entries[prefs->count].key = dup_key;
  *out_slot = &prefs->entries[prefs->count];
  prefs->count += 1u;
  return CFC_OK;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Checks whether `entry` matches `sig_type` and extracts its payload.
 * @param entry Candidate entry (may be NULL when absent/removed).
 * @param sig_type Observed signal payload type.
 * @param fallback Default payload used when absent or incompatible.
 * @param out_payload Non-NULL output receiving payload to emit.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_resolve_obs_payload_destroy(
    const cfc_pref_entry_t *entry, cfc_signal_type_e sig_type,
    cfc_signal_payload_u fallback, cfc_signal_payload_u *out_payload) {
  *out_payload = fallback;
  if (entry == NULL) {
    return CFC_OK;
  }
  if (sig_type == CFC_SIGNAL_TYPE_STRING &&
      entry->type == CFC_PREF_VAL_STRING) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->str_val = entry->str_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_INT32 &&
             entry->type == CFC_PREF_VAL_INT32) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->i32_val = entry->i32_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_INT64 &&
             entry->type == CFC_PREF_VAL_INT64) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->i64_val = entry->i64_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_FLOAT64 &&
             entry->type == CFC_PREF_VAL_FLOAT64) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->f64_val = entry->f64_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_BOOL &&
             entry->type == CFC_PREF_VAL_BOOL) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->bool_val = entry->bool_val;
  }
  return CFC_OK;
}

/**
 * @brief Notifies any registered observer signal watching `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL mutated or removed key.
 * @param entry Updated entry pointer, or NULL when `key` was removed.
 * @return `CFC_OK` on success, or signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_notify_key_observers(
    cfc_preferences_t *prefs, const char *key, const cfc_pref_entry_t *entry) {
  size_t i;
  cfc_signal_payload_u pay;
  cfc_error_e rc;

  for (i = 0u; i < prefs->obs_count; ++i) {
    if (strcmp(prefs->observers[i].key, key) == 0) {
      rc = cfc_pref_resolve_obs_payload_destroy(
          entry, prefs->observers[i].sig_type, prefs->observers[i].default_val,
          &pay);
      return cfc_pref_err_acc_destroy(
          cfc_signal_set(prefs->observers[i].signal, pay), rc);
    }
  }
  return CFC_OK;
}

/**
 * @brief Sets an observer `cfc_signal_t *` while preserving `prev_err`.
 * @param sig Non-NULL observer signal handle.
 * @param val Payload to publish.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_sig_set_acc_destroy(
    cfc_signal_t *sig, cfc_signal_payload_u val, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_signal_set(sig, val), prev_err);
}

/**
 * @brief Destroys `*sig_ptr` while preserving `prev_err`.
 * @param sig_ptr Non-NULL address of `cfc_signal_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_sig_destroy(cfc_signal_t **sig_ptr,
                                                       cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Marks `prefs` dirty, flushes immediately if `auto_flush == CFC_TRUE`,
 * and preserves `prev_err`.
 * @param prefs Non-NULL preferences handle.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise flush result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_commit_mutation_acc_destroy(
    cfc_preferences_t *prefs, cfc_error_e prev_err) {
  prefs->is_dirty = CFC_TRUE;
  if (prefs->auto_flush == CFC_TRUE) {
    return cfc_pref_err_acc_destroy(cfc_preferences_flush(prefs), prev_err);
  }
  return prev_err;
}

/**
 * @brief Notifies any registered observer watching `key`, commits/flushes the
 * mutation if `auto_flush == CFC_TRUE`, and preserves `prev_err`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL mutated or removed key.
 * @param entry Updated entry pointer, or NULL when `key` was removed.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_finalize_key_mutation_destroy(
    cfc_preferences_t *prefs, const char *key, const cfc_pref_entry_t *entry,
    cfc_error_e prev_err) {
#ifndef CFC_NO_SIGNALS
  return cfc_pref_commit_mutation_acc_destroy(
      prefs, cfc_pref_err_acc_destroy(
                 cfc_pref_notify_key_observers(prefs, key, entry), prev_err));
#else
  return cfc_pref_commit_mutation_acc_destroy(
      prefs,
      (cfc_error_e)((int)prev_err + (((key != NULL) + (entry != NULL)) * 0)));
#endif
}

/* ========================================================================== */
/* Public Lifecycle API (`open`, `flush`, `close`)                            */
/* ========================================================================== */

#ifndef CFC_NO_ROOM
/**
 * @brief Closes `*db_ptr` while preserving `prev_err`.
 * @param db_ptr Non-NULL address of `cfc_room_db_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_room_close_destroy(cfc_room_db_t **db_ptr, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_room_db_close(db_ptr), prev_err);
}
#endif

/**
 * @brief Flushes `inst` if dirty while preserving `prev_err`.
 * @param inst Non-NULL preferences handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_if_dirty_destroy(cfc_preferences_t *inst, cfc_error_e prev_err) {
  if (inst->is_dirty == CFC_TRUE) {
    return cfc_pref_err_acc_destroy(cfc_preferences_flush(inst), prev_err);
  }
  return prev_err;
}

/**
 * @brief Closes `*prefs_ptr` without flushing during `cfc_preferences_open`
 * rollback while preserving `prev_err`.
 * @param prefs_ptr Non-NULL address of `cfc_preferences_t *`.
 * @param prev_err Primary open error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_open_rollback_destroy(
    cfc_preferences_t **prefs_ptr, cfc_error_e prev_err) {
  (*prefs_ptr)->is_dirty = CFC_FALSE;
  return cfc_pref_err_acc_destroy(cfc_preferences_close(prefs_ptr), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_open(
    const cfc_preferences_config_t *config, cfc_preferences_t **out_prefs) {
  cfc_preferences_backend_e backend;
  const cfc_allocator_t *in_alloc;
  const char *eff_path;
  void *raw;
  cfc_preferences_t *prefs;
  cfc_error_e rc;

  if (out_prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_prefs = NULL;

  backend = (config != NULL) ? config->backend : CFC_PREFS_BACKEND_MEMORY;
  if ((int)backend < (int)CFC_PREFS_BACKEND_MEMORY ||
      (int)backend > (int)CFC_PREFS_BACKEND_WASM_STORAGE) {
    return CFC_ERR_INVAL;
  }

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  if (backend == CFC_PREFS_BACKEND_CFS_JSON) {
    if (config->file_path == NULL || config->file_path[0] == '\0') {
      return CFC_ERR_INVAL;
    }
  } else if (backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifdef CFC_NO_ROOM
    return CFC_ERR_UNSUPPORTED;
#else
    if (config->room_db == NULL &&
        (config->file_path == NULL || config->file_path[0] == '\0')) {
      return CFC_ERR_INVAL;
    }
#endif
  } else if (backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    if (config->wasm_vtable != NULL) {
      if (config->wasm_vtable->get_item_fn == NULL ||
          config->wasm_vtable->set_item_fn == NULL) {
        return CFC_ERR_INVAL;
      }
    }
#if !defined(__EMSCRIPTEN__)
    else {
      return CFC_ERR_UNSUPPORTED;
    }
#endif
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_preferences_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  prefs = (cfc_preferences_t *)raw;
  if (in_alloc != NULL) {
    prefs->custom_alloc = *in_alloc;
    prefs->alloc = &prefs->custom_alloc;
  }
  prefs->backend = backend;
  if (config != NULL) {
    prefs->auto_flush = config->auto_flush;
#ifndef CFC_NO_SIGNALS
    prefs->signal_graph = config->signal_graph;
#endif
    if (config->wasm_vtable != NULL) {
      prefs->wasm_vtable = *config->wasm_vtable;
      prefs->has_wasm_vtable = CFC_TRUE;
    }
  }

  eff_path = (config != NULL) ? config->file_path : NULL;
  if (backend == CFC_PREFS_BACKEND_WASM_STORAGE &&
      (eff_path == NULL || eff_path[0] == '\0')) {
    eff_path = "_cfc_preferences";
  }
  if (eff_path != NULL && eff_path[0] != '\0') {
    rc = cfc_strdup(prefs->alloc, eff_path, &prefs->file_path);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  if (backend == CFC_PREFS_BACKEND_CFS_JSON) {
    rc = cfc_pref_load_cfs_json(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else if (backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifndef CFC_NO_ROOM
    if (config->room_db != NULL) {
      prefs->room_db = config->room_db;
      prefs->owns_room_db = CFC_FALSE;
    } else {
      cfc_room_config_t rcfg;
      memset(&rcfg, 0, sizeof(rcfg));
      rcfg.db_path = prefs->file_path;
      rcfg.allocator = prefs->alloc;
      rc = cfc_room_db_open(&rcfg, &prefs->room_db);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      prefs->owns_room_db = CFC_TRUE;
    }
    rc = cfc_pref_load_room_sqlite(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
#endif
  } else if (backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    rc = cfc_pref_load_wasm(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  prefs->is_dirty = CFC_FALSE;
  *out_prefs = prefs;
  return CFC_OK;

cleanup:
  return cfc_pref_open_rollback_destroy(&prefs, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_flush(cfc_preferences_t *prefs) {
  cfc_error_e rc;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  if (prefs->backend == CFC_PREFS_BACKEND_CFS_JSON) {
    rc = cfc_pref_flush_cfs_json(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
  } else if (prefs->backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifndef CFC_NO_ROOM
    rc = cfc_pref_flush_room_sqlite(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
#endif
  } else if (prefs->backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    rc = cfc_pref_flush_wasm(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  prefs->is_dirty = CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_close(cfc_preferences_t **prefs) {
  cfc_preferences_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t i;
  void *raw;
  cfc_error_e err;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *prefs;
  if (inst == NULL) {
    return CFC_OK;
  }
  *prefs = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = cfc_pref_flush_if_dirty_destroy(inst, CFC_OK);

#ifndef CFC_NO_SIGNALS
  for (i = 0u; i < inst->obs_count; ++i) {
    err = cfc_pref_sig_destroy(&inst->observers[i].signal, err);
    if (inst->observers[i].sig_type == CFC_SIGNAL_TYPE_STRING &&
        inst->observers[i].default_val.str_val != NULL) {
      raw = (void *)inst->observers[i].default_val.str_val;
      inst->observers[i].default_val.str_val = NULL;
      err = cfc_pref_free_acc_destroy(alloc, &raw, err);
    }
    raw = (void *)inst->observers[i].key;
    inst->observers[i].key = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)inst->observers;
  inst->observers = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);
#endif

  for (i = 0u; i < inst->count; ++i) {
    err = cfc_pref_clear_entry_val_destroy(alloc, &inst->entries[i], err);
    raw = (void *)inst->entries[i].key;
    inst->entries[i].key = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)inst->entries;
  inst->entries = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);

#ifndef CFC_NO_ROOM
  if (inst->owns_room_db == CFC_TRUE) {
    err = cfc_pref_room_close_destroy(&inst->room_db, err);
  }
#endif

  raw = (void *)inst->file_path;
  inst->file_path = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst;
  return cfc_pref_free_acc_destroy(alloc, &raw, err);
}

/* ========================================================================== */
/* Typed KV Setters, Getters, Removal, Clear & Reactive `observe_key`         */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_pref_put_str_internal(cfc_preferences_t *prefs, const char *key,
                          cfc_pref_val_type_e val_type, const char *str_val) {
  char *dup_val;
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || str_val == NULL) {
    return CFC_ERR_INVAL;
  }
  dup_val = NULL;
  rc = cfc_strdup(prefs->alloc, str_val, &dup_val);
  if (rc != CFC_OK) {
    return rc;
  }
  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  old_val = *slot;
  slot->type = val_type;
  slot->str_val = dup_val;
  slot->blob_data = NULL;
  slot->blob_len = 0u;
  dup_val = NULL;
  prefs->is_dirty = CFC_TRUE;
  if (val_type == CFC_PREF_VAL_SECRET) {
    prefs->has_secrets = CFC_TRUE;
  }

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);

cleanup:
  return cfc_pref_scrub_free_str_destroy(prefs->alloc, &dup_val, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_string(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const char *value) {
  return cfc_pref_put_str_internal(prefs, key, CFC_PREF_VAL_STRING, value);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_string(
    const cfc_preferences_t *prefs, const char *key, char **out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (out_value != NULL) {
    *out_value = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_STRING) {
    return CFC_ERR_INVAL;
  }
  return cfc_strdup(prefs->alloc, e->str_val, out_value);
}

/**
 * @brief Shared scalar setter for `INT32`, `INT64`, `FLOAT64`, and `BOOL`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty key.
 * @param val_type Scalar `cfc_pref_val_type_e`.
 * @param i32_v `INT32` value.
 * @param i64_v `INT64` value.
 * @param f64_v `FLOAT64` value.
 * @param bool_v `BOOL` value.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_put_scalar(
    cfc_preferences_t *prefs, const char *key, cfc_pref_val_type_e val_type,
    int32_t i32_v, int64_t i64_v, double f64_v, cfc_bool_e bool_v) {
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    return rc;
  }
  old_val = *slot;
  slot->type = val_type;
  slot->str_val = NULL;
  slot->blob_data = NULL;
  slot->blob_len = 0u;
  slot->i32_val = i32_v;
  slot->i64_val = i64_v;
  slot->f64_val = f64_v;
  slot->bool_val = bool_v;
  prefs->is_dirty = CFC_TRUE;

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_int32(cfc_preferences_t *prefs,
                                                     const char *key,
                                                     int32_t value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_INT32, value, (int64_t)0,
                             0.0, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_int32(
    const cfc_preferences_t *prefs, const char *key, int32_t *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_INT32) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->i32_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_int64(cfc_preferences_t *prefs,
                                                     const char *key,
                                                     int64_t value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_INT64, 0, value, 0.0,
                             CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_int64(
    const cfc_preferences_t *prefs, const char *key, int64_t *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_INT64) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->i64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_float64(cfc_preferences_t *prefs,
                                                       const char *key,
                                                       double value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_FLOAT64, 0, (int64_t)0,
                             value, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_float64(
    const cfc_preferences_t *prefs, const char *key, double *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_FLOAT64) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->f64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_bool(cfc_preferences_t *prefs,
                                                    const char *key,
                                                    cfc_bool_e value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_BOOL, 0, (int64_t)0, 0.0,
                             (value == CFC_TRUE) ? CFC_TRUE : CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_bool(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_BOOL) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->bool_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_binary(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const void *data,
                                                      size_t len) {
  void *dup_blob;
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' ||
      (len > 0u && data == NULL)) {
    return CFC_ERR_INVAL;
  }
  dup_blob = NULL;
  if (len > 0u) {
    rc = cfc_alloc_malloc(prefs->alloc, len, &dup_blob);
    if (rc != CFC_OK) {
      return rc;
    }
    memcpy(dup_blob, data, len);
  }

  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  old_val = *slot;
  slot->type = CFC_PREF_VAL_BINARY;
  slot->str_val = NULL;
  slot->blob_data = (unsigned char *)dup_blob;
  slot->blob_len = len;
  dup_blob = NULL;
  prefs->is_dirty = CFC_TRUE;

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);

cleanup:
  return cfc_pref_free_acc_destroy(prefs->alloc, &dup_blob, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_preferences_get_binary(const cfc_preferences_t *prefs, const char *key,
                           void **out_data, size_t *out_len) {
  const cfc_pref_entry_t *e;
  void *dup_blob;
  cfc_error_e rc;

  if (out_data != NULL) {
    *out_data = NULL;
  }
  if (out_len != NULL) {
    *out_len = 0u;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_data == NULL ||
      out_len == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_BINARY) {
    return CFC_ERR_INVAL;
  }
  if (e->blob_len == 0u) {
    return CFC_OK;
  }
  dup_blob = NULL;
  rc = cfc_alloc_malloc(prefs->alloc, e->blob_len, &dup_blob);
  if (rc != CFC_OK) {
    return rc;
  }
  memcpy(dup_blob, e->blob_data, e->blob_len);
  *out_data = dup_blob;
  *out_len = e->blob_len;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_has_key(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_exists) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_exists == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  *out_exists = (e != NULL) ? CFC_TRUE : CFC_FALSE;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_remove_key(cfc_preferences_t *prefs,
                                                      const char *key) {
  size_t i;
  size_t j;
  void *key_raw;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &prefs->entries[i],
                                            CFC_OK);
      key_raw = (void *)prefs->entries[i].key;
      rc = cfc_pref_free_acc_destroy(prefs->alloc, &key_raw, rc);
      for (j = i; j + 1u < prefs->count; ++j) {
        prefs->entries[j] = prefs->entries[j + 1u];
      }
      prefs->count -= 1u;
      return cfc_pref_finalize_key_mutation_destroy(prefs, key, NULL, rc);
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_clear_all(cfc_preferences_t *prefs) {
  size_t i;
  void *key_raw;
  cfc_error_e err;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  err = CFC_OK;
  for (i = 0u; i < prefs->count; ++i) {
    err =
        cfc_pref_clear_entry_val_destroy(prefs->alloc, &prefs->entries[i], err);
    key_raw = (void *)prefs->entries[i].key;
    prefs->entries[i].key = NULL;
    err = cfc_pref_free_acc_destroy(prefs->alloc, &key_raw, err);
  }
  prefs->count = 0u;
  prefs->is_dirty = CFC_TRUE;

#ifndef CFC_NO_SIGNALS
  for (i = 0u; i < prefs->obs_count; ++i) {
    err = cfc_pref_sig_set_acc_destroy(prefs->observers[i].signal,
                                       prefs->observers[i].default_val, err);
  }
#endif
  return cfc_pref_commit_mutation_acc_destroy(prefs, err);
}

CFC_NO_DISCARD cfc_error_e
cfc_preferences_observe_key(cfc_preferences_t *prefs, const char *key,
                            cfc_signal_payload_u default_payload,
                            cfc_signal_type_e type, cfc_signal_t **out_signal) {
#ifdef CFC_NO_SIGNALS
  int guard_zero;
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  guard_zero = ((prefs == NULL) + (key == NULL) +
                (default_payload.ptr_val == NULL) + ((int)type == 0)) *
               0;
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + guard_zero);
#else
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_key;
  char *dup_def_str;
  cfc_signal_payload_u def_copy;
  cfc_signal_payload_u init_pay;
  const cfc_pref_entry_t *existing;
  cfc_signal_options_t sopts;
  cfc_signal_t *sig;
  cfc_error_e rc;

  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  if (type != CFC_SIGNAL_TYPE_INT32 && type != CFC_SIGNAL_TYPE_INT64 &&
      type != CFC_SIGNAL_TYPE_FLOAT64 && type != CFC_SIGNAL_TYPE_BOOL &&
      type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }

  for (i = 0u; i < prefs->obs_count; ++i) {
    if (strcmp(prefs->observers[i].key, key) == 0) {
      if (prefs->observers[i].sig_type != type) {
        return CFC_ERR_CONFLICT;
      }
      *out_signal = prefs->observers[i].signal;
      return CFC_OK;
    }
  }

  if (prefs->obs_count == prefs->obs_cap) {
    new_cap = (prefs->obs_cap == 0u) ? 4u : (prefs->obs_cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(prefs->alloc, prefs->observers,
                           new_cap * sizeof(cfc_pref_observer_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    prefs->observers = (cfc_pref_observer_t *)raw;
    prefs->obs_cap = new_cap;
  }

  dup_key = NULL;
  rc = cfc_strdup(prefs->alloc, key, &dup_key);
  if (rc != CFC_OK) {
    return rc;
  }

  def_copy = default_payload;
  dup_def_str = NULL;
  if (type == CFC_SIGNAL_TYPE_STRING && default_payload.str_val != NULL) {
    rc = cfc_strdup(prefs->alloc, default_payload.str_val, &dup_def_str);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    def_copy.str_val = dup_def_str;
  }

  existing = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &existing);
  rc = cfc_pref_err_acc_destroy(
      cfc_pref_resolve_obs_payload_destroy(existing, type, def_copy, &init_pay),
      rc);

  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = prefs->alloc;
  sig = NULL;
  rc = cfc_pref_err_acc_destroy(cfc_signal_create_in_graph(prefs->signal_graph,
                                                           init_pay, type,
                                                           &sopts, &sig),
                                rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  prefs->observers[prefs->obs_count].key = dup_key;
  prefs->observers[prefs->obs_count].sig_type = type;
  prefs->observers[prefs->obs_count].default_val = def_copy;
  prefs->observers[prefs->obs_count].signal = sig;
  prefs->obs_count += 1u;
  *out_signal = sig;
  return CFC_OK;

cleanup:
  raw = (void *)dup_def_str;
  rc = cfc_pref_free_acc_destroy(prefs->alloc, &raw, rc);
  raw = (void *)dup_key;
  return cfc_pref_free_acc_destroy(prefs->alloc, &raw, rc);
#endif
}
