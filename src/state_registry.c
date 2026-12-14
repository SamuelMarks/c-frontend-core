/**
 * @file state_registry.c
 * @brief Keyed application state registry for reactive signal lookup, sharing,
 * and mutation.
 */

/* clang-format off */
#include <string.h>
#include "cfc/state_registry.h"
#include "cfc/string_safe.h"
/* clang-format on */

/** @brief Initial entry capacity for a state registry table. */
#define CFC_REGISTRY_INITIAL_CAP ((size_t)8)

/**
 * @brief Key-to-signal entry stored in cfc_state_registry_t.
 */
typedef struct cfc_registry_entry {
  /** @brief Owned heap-duplicated NUL-terminated key string. */
  char *key;
  /** @brief Borrowed registered signal handle. */
  cfc_signal_t *sig;
} cfc_registry_entry_t;

/**
 * @brief Internal representation of an application state registry.
 */
struct cfc_state_registry {
  /** @brief Non-zero when custom_alloc was supplied at creation time. */
  int has_custom_alloc;
  /** @brief Custom allocator vtable when has_custom_alloc != 0. */
  cfc_allocator_t custom_alloc;
  /** @brief Thread synchronization mutex handle. */
  cfc_mutex_t *mutex;
  /** @brief Dynamic array of key/signal bindings. */
  cfc_registry_entry_t *entries;
  /** @brief Number of active entries in entries[]. */
  size_t count;
  /** @brief Allocated element capacity of entries[]. */
  size_t cap;
};

/** @brief Process-wide lazy global state registry singleton. */
static cfc_state_registry_t *g_cfc_global_registry = NULL;

/**
 * @brief Preserves the earliest non-OK `cfc_error_e` encountered during state
 * registry cleanup.
 * @param new_err Newly observed cleanup error code.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise `new_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_reg_err_acc_destroy(cfc_error_e new_err, cfc_error_e prev_err) {
  if (prev_err != CFC_OK) {
    return prev_err;
  }
  return new_err;
}

/**
 * @brief Frees `*ptr_ref` via `alloc`, clears `*ptr_ref = NULL`, and preserves
 * `prev_err`.
 * @param alloc Optional allocator (NULL uses default allocator).
 * @param ptr_ref Non-NULL address of pointer to free.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_alloc_free_ptr`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_reg_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr_ref, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr_ref;
  *ptr_ref = NULL;
  return cfc_reg_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Unlocks `mutex` and accumulates any unlock error behind `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_unlock`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_reg_unlock_acc_destroy(cfc_mutex_t *mutex, cfc_error_e prev_err) {
  return cfc_reg_err_acc_destroy(cfc_mutex_unlock(mutex), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_create(
    const cfc_allocator_t *alloc, cfc_sync_mode_e sync_mode,
    cfc_state_registry_t **out_reg) {
  cfc_error_e rc;
  void *raw;
  cfc_state_registry_t *reg;

  if (out_reg == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_reg = NULL;
  if (sync_mode != CFC_SYNC_SINGLE_THREADED &&
      sync_mode != CFC_SYNC_MULTI_THREADED) {
    return CFC_ERR_INVAL;
  }
  if (alloc != NULL) {
    if (alloc->malloc_fn == NULL || alloc->realloc_fn == NULL ||
        alloc->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }

  raw = NULL;
  rc = cfc_alloc_calloc(alloc, 1, sizeof(cfc_state_registry_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  reg = (cfc_state_registry_t *)raw;
  if (alloc != NULL) {
    reg->has_custom_alloc = 1;
    reg->custom_alloc = *alloc;
  }

  rc = cfc_mutex_create(sync_mode, alloc, &reg->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_reg = reg;
  return CFC_OK;

cleanup:
  return cfc_reg_free_acc_destroy(alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_state_registry_destroy(cfc_state_registry_t **reg) {
  cfc_error_e rc;
  cfc_state_registry_t *inst;
  int has_alloc;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *ralloc;
  void *raw_key;
  void *entries_buf;
  void *raw_inst;
  size_t i;

  if (reg == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *reg;
  if (inst == NULL) {
    return CFC_OK;
  }

  rc = cfc_mutex_destroy(&inst->mutex);
  if (inst->mutex != NULL) {
    return rc;
  }

  *reg = NULL;
  has_alloc = inst->has_custom_alloc;
  alloc_copy = inst->custom_alloc;
  ralloc = has_alloc ? &alloc_copy : NULL;

  for (i = 0; i < inst->count; ++i) {
    raw_key = (void *)inst->entries[i].key;
    inst->entries[i].key = NULL;
    rc = cfc_reg_free_acc_destroy(ralloc, &raw_key, rc);
  }
  inst->count = 0;

  entries_buf = (void *)inst->entries;
  inst->entries = NULL;
  inst->cap = 0;
  rc = cfc_reg_free_acc_destroy(ralloc, &entries_buf, rc);

  raw_inst = (void *)inst;
  return cfc_reg_free_acc_destroy(ralloc, &raw_inst, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_register_signal(
    cfc_state_registry_t *reg, const char *key, cfc_signal_t *sig) {
  cfc_error_e rc;
  const cfc_allocator_t *ralloc;
  char *dup_key;
  void *dup_raw;
  size_t i;
  size_t new_cap;
  void *new_arr;

  if (reg == NULL || key == NULL || key[0] == '\0' || sig == NULL) {
    return CFC_ERR_INVAL;
  }
  ralloc = reg->has_custom_alloc ? &reg->custom_alloc : NULL;

  rc = cfc_mutex_lock(reg->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  dup_key = NULL;
  for (i = 0; i < reg->count; ++i) {
    if (strcmp(reg->entries[i].key, key) == 0) {
      rc = CFC_ERR_CONFLICT;
      goto cleanup;
    }
  }

  rc = cfc_strdup(ralloc, key, &dup_key);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (reg->count == reg->cap) {
    new_cap = (reg->cap == 0) ? CFC_REGISTRY_INITIAL_CAP : (reg->cap * 2);
    rc = cfc_alloc_realloc(ralloc, reg->entries,
                           new_cap * sizeof(cfc_registry_entry_t), &new_arr);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    reg->entries = (cfc_registry_entry_t *)new_arr;
    reg->cap = new_cap;
  }

  reg->entries[reg->count].key = dup_key;
  reg->entries[reg->count].sig = sig;
  reg->count += 1;
  dup_key = NULL;
  rc = CFC_OK;

cleanup:
  dup_raw = (void *)dup_key;
  rc = cfc_reg_free_acc_destroy(ralloc, &dup_raw, rc);
  return cfc_reg_unlock_acc_destroy(reg->mutex, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_unregister_signal(
    cfc_state_registry_t *reg, const char *key) {
  cfc_error_e rc;
  const cfc_allocator_t *ralloc;
  void *old_raw;
  size_t i;

  if (reg == NULL || key == NULL || key[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  ralloc = reg->has_custom_alloc ? &reg->custom_alloc : NULL;

  rc = cfc_mutex_lock(reg->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = CFC_ERR_NOT_FOUND;
  for (i = 0; i < reg->count; ++i) {
    if (strcmp(reg->entries[i].key, key) == 0) {
      old_raw = (void *)reg->entries[i].key;
      reg->count -= 1;
      reg->entries[i] = reg->entries[reg->count];
      rc = cfc_reg_free_acc_destroy(ralloc, &old_raw, CFC_OK);
      break;
    }
  }

  return cfc_reg_unlock_acc_destroy(reg->mutex, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_get_signal(
    const cfc_state_registry_t *reg, const char *key, cfc_signal_t **out_sig) {
  cfc_error_e rc;
  size_t i;

  if (reg == NULL || key == NULL || key[0] == '\0' || out_sig == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_sig = NULL;

  rc = cfc_mutex_lock(reg->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = CFC_ERR_NOT_FOUND;
  for (i = 0; i < reg->count; ++i) {
    if (strcmp(reg->entries[i].key, key) == 0) {
      *out_sig = reg->entries[i].sig;
      rc = CFC_OK;
      break;
    }
  }

  return cfc_reg_unlock_acc_destroy(reg->mutex, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_state_registry_get_value(const cfc_state_registry_t *reg, const char *key,
                             cfc_signal_payload_u *out_val) {
  cfc_error_e rc;
  cfc_signal_t *sig;
  if (out_val == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_state_registry_get_signal(reg, key, &sig);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_get(sig, out_val);
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_set_value(
    cfc_state_registry_t *reg, const char *key, cfc_signal_payload_u val) {
  cfc_error_e rc;
  cfc_signal_t *sig;
  rc = cfc_state_registry_get_signal(reg, key, &sig);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_set(sig, val);
}

CFC_NO_DISCARD cfc_error_e
cfc_state_registry_get_global(cfc_state_registry_t **out_reg) {
  cfc_error_e rc;
  if (out_reg == NULL) {
    return CFC_ERR_INVAL;
  }
  if (g_cfc_global_registry == NULL) {
    rc = cfc_state_registry_create(NULL, CFC_SYNC_MULTI_THREADED,
                                   &g_cfc_global_registry);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  *out_reg = g_cfc_global_registry;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_state_registry_shutdown_global(void) {
  return cfc_state_registry_destroy(&g_cfc_global_registry);
}
