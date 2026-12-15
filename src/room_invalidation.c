/**
 * @file room_invalidation.c
 * @brief Dynamic-bitset table InvalidationTracker (>64 tables), nested
 * savepoint dirty-bit coalescing, callback subscriptions, and monotonic INT64
 * reactive table version signals.
 */

/* clang-format off */
#include <string.h>
#include "cfc/string_safe.h"
#include "room_internal.h"
/* clang-format on */

/**
 * @brief Context passed through cfc_ui_dispatch when flushing committed table
 * invalidations onto the configured UI thread.
 */
typedef struct cfc_room_flush_ctx {
  /** @brief Owning Room database handle. */
  cfc_room_db_t *db;
  /** @brief Owned heap dirty table bitset words being flushed. */
  uint64_t *dirty_bits;
  /** @brief Number of 64-bit words in dirty_bits[]. */
  size_t word_count;
  /** @brief Reference count (`2` across heap UI dispatch, `0` on stack). */
  int refs;
  /** @brief `CFC_TRUE` when this context was heap-allocated for UI dispatch. */
  cfc_bool_e heap_ctx;
} cfc_room_flush_ctx_t;

#ifndef CFC_NO_SIGNALS
/**
 * @brief Pending signal update record collected under db->mutex before signal
 * propagation runs unlocked.
 */
typedef struct cfc_room_sig_update {
  /** @brief Borrowed table version signal handle. */
  cfc_signal_t *sig;
  /** @brief Next monotonic INT64 version value to publish. */
  int64_t version;
} cfc_room_sig_update_t;
#endif

/**
 * @brief Snapshotted observer invocation record collected under db->mutex.
 */
typedef struct cfc_room_obs_call {
  /** @brief Subscription ID (verified active prior to invoking callback). */
  uint64_t sub_id;
  /** @brief Observer callback function pointer. */
  cfc_room_invalidation_cb callback_fn;
  /** @brief User context pointer. */
  void *userdata;
  /** @brief Array of borrowed table name strings matched for this observer. */
  const char **table_names;
  /** @brief Number of entries in table_names[]. */
  size_t num_tables;
} cfc_room_obs_call_t;

CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_cleanup_destroy(cfc_room_db_t *db, cfc_error_e prev_err) {
  struct cfc_room_invalidation *inv;
  cfc_error_e err;
  cfc_error_e rc;
  size_t i;
  void *raw;

  inv = &db->invalidation;
  err = prev_err;

  for (i = 0u; i < inv->observer_count; ++i) {
    err = cfc_room_free_acc_destroy(
        db->alloc, (void **)&inv->observers[i].watch_bits, err);
  }
  raw = (void *)inv->observers;
  inv->observers = NULL;
  inv->observer_count = 0u;
  inv->observer_cap = 0u;
  err = cfc_room_free_acc_destroy(db->alloc, &raw, err);

  for (i = 0u; i < inv->table_count; ++i) {
#ifndef CFC_NO_SIGNALS
    if (inv->tables[i].version_signal != NULL) {
      rc = cfc_signal_destroy(&inv->tables[i].version_signal);
      err = cfc_room_err_acc_destroy(rc, err);
    }
#else
    rc = CFC_OK;
    err = cfc_room_err_acc_destroy(rc, err);
#endif
    err = cfc_room_free_acc_destroy(db->alloc, (void **)&inv->tables[i].name,
                                    err);
  }
  raw = (void *)inv->tables;
  inv->tables = NULL;
  inv->table_count = 0u;
  inv->table_cap = 0u;
  inv->bitset_words = 0u;
  err = cfc_room_free_acc_destroy(db->alloc, &raw, err);

  for (i = 0u; i < inv->tx_dirty_cap; ++i) {
    err = cfc_room_free_acc_destroy(db->alloc, (void **)&inv->tx_dirty_stack[i],
                                    err);
  }
  raw = (void *)inv->tx_dirty_stack;
  inv->tx_dirty_stack = NULL;
  inv->tx_dirty_cap = 0u;
  return cfc_room_free_acc_destroy(db->alloc, &raw, err);
}

/**
 * @brief Computes number of 64-bit bitset words needed for n_slots (>= 1 word).
 * @param n_slots Number of table slots.
 * @return Word count `>= 1`.
 */
static size_t cfc_room_calc_bitset_words(size_t n_slots) {
  if (n_slots == 0u) {
    return 1u;
  }
  return (n_slots + 63u) / 64u;
}

/**
 * @brief Ensures table_name is registered in inv->tables while db->mutex is
 * held, growing tables[] and tx_dirty_stack bitset words when exceeding 64*N.
 * @param db Non-NULL Room database handle (mutex locked).
 * @param table_name Non-NULL, non-empty table name.
 * @param out_slot Non-NULL output pointer receiving 0-based table slot index.
 * @return CFC_OK on success, or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_ensure_slot_locked(
    cfc_room_db_t *db, const char *table_name, size_t *out_slot) {
  struct cfc_room_invalidation *inv;
  size_t i;
  size_t new_cap;
  size_t old_words;
  size_t new_words;
  void *new_raw;
  char *dup_name;
  cfc_error_e rc;

  inv = &db->invalidation;
  for (i = 0u; i < inv->table_count; ++i) {
    if (strcmp(inv->tables[i].name, table_name) == 0) {
      *out_slot = i;
      return CFC_OK;
    }
  }

  if (inv->table_count == inv->table_cap) {
    new_cap = (inv->table_cap == 0u) ? 8u : (inv->table_cap * 2u);
    rc = cfc_alloc_realloc(db->alloc, inv->tables,
                           new_cap * sizeof(cfc_room_table_slot_t), &new_raw);
    if (rc != CFC_OK) {
      return rc;
    }
    inv->tables = (cfc_room_table_slot_t *)new_raw;
    inv->table_cap = new_cap;
  }

  new_words = cfc_room_calc_bitset_words(inv->table_cap);
  if (new_words > inv->bitset_words) {
    old_words = inv->bitset_words;
    for (i = 0u; i < inv->tx_dirty_cap; ++i) {
      rc = cfc_alloc_realloc(db->alloc, inv->tx_dirty_stack[i],
                             new_words * sizeof(uint64_t), &new_raw);
      if (rc != CFC_OK) {
        return rc;
      }
      memset((uint64_t *)new_raw + old_words, 0,
             (new_words - old_words) * sizeof(uint64_t));
      inv->tx_dirty_stack[i] = (uint64_t *)new_raw;
    }
    inv->bitset_words = new_words;
  }

  dup_name = NULL;
  rc = cfc_strdup(db->alloc, table_name, &dup_name);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&inv->tables[inv->table_count], 0, sizeof(cfc_room_table_slot_t));
  inv->tables[inv->table_count].name = dup_name;
  *out_slot = inv->table_count;
  inv->table_count += 1u;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_tx_push(cfc_room_db_t *db,
                                                         size_t new_depth) {
  struct cfc_room_invalidation *inv;
  size_t words;
  size_t new_cap;
  size_t i;
  void *new_raw;
  void *frame_raw;
  cfc_error_e rc;

  inv = &db->invalidation;
  words = cfc_room_calc_bitset_words(inv->table_cap);
  if (inv->bitset_words < words) {
    size_t old_words;
    old_words = inv->bitset_words;
    for (i = 0u; i < inv->tx_dirty_cap; ++i) {
      rc = cfc_alloc_realloc(db->alloc, inv->tx_dirty_stack[i],
                             words * sizeof(uint64_t), &new_raw);
      if (rc != CFC_OK) {
        return rc;
      }
      memset((uint64_t *)new_raw + old_words, 0,
             (words - old_words) * sizeof(uint64_t));
      inv->tx_dirty_stack[i] = (uint64_t *)new_raw;
    }
    inv->bitset_words = words;
  }

  if (new_depth > inv->tx_dirty_cap) {
    new_cap = (inv->tx_dirty_cap == 0u) ? 4u : (inv->tx_dirty_cap * 2u);
    rc = cfc_alloc_realloc(db->alloc, inv->tx_dirty_stack,
                           new_cap * sizeof(uint64_t *), &new_raw);
    if (rc != CFC_OK) {
      return rc;
    }
    inv->tx_dirty_stack = (uint64_t **)new_raw;
    for (i = inv->tx_dirty_cap; i < new_cap; ++i) {
      inv->tx_dirty_stack[i] = NULL;
    }
    for (i = inv->tx_dirty_cap; i < new_cap; ++i) {
      rc = cfc_alloc_calloc(db->alloc, inv->bitset_words, sizeof(uint64_t),
                            &frame_raw);
      if (rc != CFC_OK) {
        inv->tx_dirty_cap = i;
        return rc;
      }
      inv->tx_dirty_stack[i] = (uint64_t *)frame_raw;
    }
    inv->tx_dirty_cap = new_cap;
  }

  memset(inv->tx_dirty_stack[new_depth - 1u], 0,
         inv->bitset_words * sizeof(uint64_t));
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_tx_rollback_destroy(
    cfc_room_db_t *db, size_t prev_depth) {
  struct cfc_room_invalidation *inv;
  inv = &db->invalidation;
  memset(inv->tx_dirty_stack[prev_depth - 1u], 0,
         inv->bitset_words * sizeof(uint64_t));
  return CFC_OK;
}

/**
 * @brief Releases snapshotted observer call arrays while preserving prev_err.
 * @param alloc Optional allocator pointer.
 * @param calls Heap array of snapshotted observer calls (may be NULL).
 * @param count Number of entries in calls[].
 * @param prev_err Accumulated error code.
 * @return Earliest error encountered, or CFC_OK.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_obs_calls_cleanup_destroy(
    const cfc_allocator_t *alloc, cfc_room_obs_call_t *calls, size_t count,
    cfc_error_e prev_err) {
  size_t i;
  void *raw;
  cfc_error_e err;

  err = prev_err;
  if (calls == NULL) {
    return err;
  }
  for (i = 0u; i < count; ++i) {
    err = cfc_room_free_acc_destroy(alloc, (void **)&calls[i].table_names, err);
  }
  raw = (void *)calls;
  return cfc_room_free_acc_destroy(alloc, &raw, err);
}

/**
 * @brief Checks under db->mutex whether subscription sub_id is still active.
 * @param db Non-NULL Room database handle.
 * @param sub_id Subscription identifier to verify.
 * @param out_active Output pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, or mutex error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_is_sub_active(
    cfc_room_db_t *db, uint64_t sub_id, cfc_bool_e *out_active) {
  cfc_error_e rc;
  size_t i;

  *out_active = CFC_FALSE;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  for (i = 0u; i < db->invalidation.observer_count; ++i) {
    if (db->invalidation.observers[i].sub_id == sub_id) {
      *out_active = CFC_TRUE;
      break;
    }
  }
  return cfc_mutex_unlock(db->mutex);
}

/**
 * @brief Unlocks `mutex` when `is_locked == CFC_TRUE` and preserves `prev_err`.
 * @param mutex Non-NULL mutex handle.
 * @param is_locked `CFC_TRUE` if caller currently holds `mutex`.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` if non-OK, otherwise result of `cfc_mutex_unlock`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_unlock_if_held_destroy(
    cfc_mutex_t *mutex, cfc_bool_e is_locked, cfc_error_e prev_err) {
  if (is_locked == CFC_TRUE) {
    return cfc_room_mutex_unlock_destroy(mutex, prev_err);
  }
  return prev_err;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Ends a signal batch when `in_batch == CFC_TRUE` and preserves earliest
 * error across `prev_err` and `batch_end`.
 * @param graph Optional signal graph handle.
 * @param in_batch `CFC_TRUE` if a batch scope is currently open.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` if non-OK, otherwise `batch_end` result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_batch_end_if_open_destroy(
    cfc_signal_graph_t *graph, cfc_bool_e in_batch, cfc_error_e prev_err) {
  if (in_batch == CFC_TRUE) {
    return cfc_room_err_acc_destroy(cfc_signal_batch_end(graph), prev_err);
  }
  return prev_err;
}
#endif

/**
 * @brief Acquires `mutex` during teardown refcount updates, returning its
 * `cfc_error_e` status so callers can still release resources on fault.
 * @param mutex Non-NULL mutex handle.
 * @return `CFC_OK` if locked, or mutex lock error.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_try_lock_destroy(cfc_mutex_t *mutex) {
  return cfc_mutex_lock(mutex);
}

/**
 * @brief Releases one (or both, on unqueued `dispatch_fn` failure) reference(s)
 * on a heap-allocated `cfc_room_flush_ctx_t` while preserving `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param hctx Non-NULL heap flush context.
 * @param from_caller `CFC_TRUE` when releasing the caller reference in
 * `cfc_room_flush_bits`, `CFC_FALSE` when releasing the task reference.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_room_hctx_release_destroy(cfc_room_db_t *db, cfc_room_flush_ctx_t *hctx,
                              cfc_bool_e from_caller, cfc_error_e prev_err) {
  cfc_allocator_t local_alloc;
  const cfc_allocator_t *alloc;
  cfc_bool_e should_free;
  void *bits_raw;
  void *ctx_raw;
  cfc_error_e lock_rc;
  cfc_error_e err;

  alloc = NULL;
  if (db->alloc != NULL) {
    local_alloc = db->custom_alloc;
    alloc = &local_alloc;
  }
  err = prev_err;
  lock_rc = cfc_room_try_lock_destroy(db->mutex);
  if (lock_rc != CFC_OK) {
    err = cfc_room_err_acc_destroy(lock_rc, err);
  }
  if (from_caller == CFC_TRUE && prev_err != CFC_OK && hctx->refs == 2) {
    hctx->refs = 0;
  } else {
    hctx->refs -= 1;
  }
  should_free = (hctx->refs == 0) ? CFC_TRUE : CFC_FALSE;
  if (lock_rc == CFC_OK) {
    err = cfc_room_mutex_unlock_destroy(db->mutex, err);
  }
  if (should_free == CFC_TRUE) {
    bits_raw = (void *)hctx->dirty_bits;
    hctx->dirty_bits = NULL;
    ctx_raw = (void *)hctx;
    err = cfc_room_free_acc_destroy(alloc, &bits_raw, err);
    err = cfc_room_free_acc_destroy(alloc, &ctx_raw, err);
  }
  return err;
}

/**
 * @brief UI-thread task updating reactive table version signals and invoking
 * matching table invalidation observers inside a coalesced signal batch.
 * @param task_arg Pointer to cfc_room_flush_ctx_t.
 * @return CFC_OK on success, or percolated signal/observer error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_flush_ui_task(void *task_arg) {
  cfc_room_flush_ctx_t *ctx;
  cfc_room_db_t *db;
  struct cfc_room_invalidation *inv;
  cfc_allocator_t local_alloc;
  const cfc_allocator_t *alloc;
  cfc_bool_e heap_ctx;
  void *bits_raw;
  cfc_error_e rc;
  size_t s;
  size_t i;
  size_t w;
  size_t min_words;
  size_t matched;
  cfc_room_obs_call_t *calls;
  size_t call_count;
  void *raw;
  cfc_bool_e is_active;
  cfc_bool_e is_locked;
#ifndef CFC_NO_SIGNALS
  cfc_room_sig_update_t *sig_updates;
  size_t sig_count;
  void *sig_raw;
  cfc_bool_e in_batch;
#endif

  ctx = (cfc_room_flush_ctx_t *)task_arg;
  db = ctx->db;
  inv = &db->invalidation;
  alloc = NULL;
  if (db->alloc != NULL) {
    local_alloc = db->custom_alloc;
    alloc = &local_alloc;
  }
  heap_ctx = ctx->heap_ctx;
  calls = NULL;
  call_count = 0u;
  is_locked = CFC_FALSE;
#ifndef CFC_NO_SIGNALS
  sig_updates = NULL;
  sig_count = 0u;
  in_batch = CFC_FALSE;
#endif

  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_locked = CFC_TRUE;

#ifndef CFC_NO_SIGNALS
  rc = cfc_alloc_calloc(db->alloc, inv->table_count,
                        sizeof(cfc_room_sig_update_t), &sig_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  sig_updates = (cfc_room_sig_update_t *)sig_raw;
#endif

  for (s = 0u; s < inv->table_count; ++s) {
    w = s / 64u;
    if (w < ctx->word_count &&
        (ctx->dirty_bits[w] & (((uint64_t)1u) << (s % 64u))) != 0u) {
      inv->tables[s].version += (int64_t)1;
#ifndef CFC_NO_SIGNALS
      if (inv->tables[s].version_signal != NULL) {
        sig_updates[sig_count].sig = inv->tables[s].version_signal;
        sig_updates[sig_count].version = inv->tables[s].version;
        sig_count += 1u;
      }
#endif
    }
  }

  if (inv->observer_count > 0u) {
    rc = cfc_alloc_calloc(db->alloc, inv->observer_count,
                          sizeof(cfc_room_obs_call_t), &raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    calls = (cfc_room_obs_call_t *)raw;

    for (i = 0u; i < inv->observer_count; ++i) {
      min_words = (inv->observers[i].word_count < ctx->word_count)
                      ? inv->observers[i].word_count
                      : ctx->word_count;
      matched = 0u;
      for (w = 0u; w < min_words; ++w) {
        if ((inv->observers[i].watch_bits[w] & ctx->dirty_bits[w]) != 0u) {
          matched = 1u;
          break;
        }
      }
      if (matched == 0u) {
        continue;
      }

      rc = cfc_alloc_calloc(db->alloc, inv->table_count, sizeof(const char *),
                            &raw);
      if (rc != CFC_OK) {
        goto cleanup;
      }

      calls[call_count].sub_id = inv->observers[i].sub_id;
      calls[call_count].callback_fn = inv->observers[i].callback_fn;
      calls[call_count].userdata = inv->observers[i].userdata;
      calls[call_count].table_names = (const char **)raw;
      calls[call_count].num_tables = 0u;

      for (s = 0u; s < inv->table_count; ++s) {
        w = s / 64u;
        if (w < min_words) {
          if (((inv->observers[i].watch_bits[w] & ctx->dirty_bits[w]) &
               (((uint64_t)1u) << (s % 64u))) != 0u) {
            calls[call_count].table_names[calls[call_count].num_tables] =
                inv->tables[s].name;
            calls[call_count].num_tables += 1u;
          }
        }
      }
      call_count += 1u;
    }
  }

  is_locked = CFC_FALSE;
  rc = cfc_mutex_unlock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }

#ifndef CFC_NO_SIGNALS
  rc = cfc_signal_batch_begin(db->signal_graph);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  in_batch = CFC_TRUE;

  for (i = 0u; i < sig_count; ++i) {
    rc = cfc_signal_int64_set(sig_updates[i].sig, sig_updates[i].version);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
#endif

  for (i = 0u; i < call_count; ++i) {
    is_active = CFC_FALSE;
    rc = cfc_room_err_acc_destroy(
        cfc_room_is_sub_active(db, calls[i].sub_id, &is_active), rc);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    if (is_active == CFC_TRUE) {
      rc = calls[i].callback_fn(db, calls[i].table_names, calls[i].num_tables,
                                calls[i].userdata);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
  }

cleanup:
  rc = cfc_room_obs_calls_cleanup_destroy(alloc, calls, call_count, rc);
#ifndef CFC_NO_SIGNALS
  rc = cfc_room_free_acc_destroy(alloc, (void **)&sig_updates, rc);
  rc = cfc_room_batch_end_if_open_destroy(db->signal_graph, in_batch, rc);
#endif
  rc = cfc_room_unlock_if_held_destroy(db->mutex, is_locked, rc);
  bits_raw = (void *)ctx->dirty_bits;
  ctx->dirty_bits = NULL;
  rc = cfc_room_free_acc_destroy(alloc, &bits_raw, rc);
  if (heap_ctx == CFC_TRUE) {
    rc = cfc_room_hctx_release_destroy(db, ctx, CFC_FALSE, rc);
  }
  return rc;
}

/**
 * @brief Dispatches `*io_bits_raw` notifications through `db->ui_dispatcher`,
 * transferring ownership of `*io_bits_raw` into a reference-counted heap task
 * context when a `dispatch_fn` is configured.
 * @param db Non-NULL Room database handle.
 * @param io_bits_raw Non-NULL address of heap bitset buffer (cleared on
 * handoff).
 * @param word_count Number of 64-bit words in `*io_bits_raw`.
 * @return CFC_OK on success, or percolated error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_room_flush_bits(cfc_room_db_t *db,
                                                      void **io_bits_raw,
                                                      size_t word_count) {
  cfc_room_flush_ctx_t stack_ctx;
  cfc_room_flush_ctx_t *hctx;
  void *ctx_raw;
  cfc_error_e rc;

  if (db->ui_dispatcher.dispatch_fn == NULL) {
    stack_ctx.db = db;
    stack_ctx.dirty_bits = (uint64_t *)(*io_bits_raw);
    stack_ctx.word_count = word_count;
    stack_ctx.refs = 0;
    stack_ctx.heap_ctx = CFC_FALSE;
    *io_bits_raw = NULL;
    return cfc_room_flush_ui_task(&stack_ctx);
  }

  ctx_raw = NULL;
  rc = cfc_alloc_calloc(db->alloc, 1u, sizeof(cfc_room_flush_ctx_t), &ctx_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  hctx = (cfc_room_flush_ctx_t *)ctx_raw;
  hctx->db = db;
  hctx->dirty_bits = (uint64_t *)(*io_bits_raw);
  hctx->word_count = word_count;
  hctx->refs = 2;
  hctx->heap_ctx = CFC_TRUE;
  *io_bits_raw = NULL;

  return cfc_room_hctx_release_destroy(
      db, hctx, CFC_TRUE,
      db->ui_dispatcher.dispatch_fn(cfc_room_flush_ui_task, hctx,
                                    db->ui_dispatcher.ui_ctx));
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_tx_merge_locked_destroy(
    cfc_room_db_t *db, size_t prev_depth) {
  struct cfc_room_invalidation *inv;
  size_t w;

  inv = &db->invalidation;
  for (w = 0u; w < inv->bitset_words; ++w) {
    inv->tx_dirty_stack[prev_depth - 2u][w] |=
        inv->tx_dirty_stack[prev_depth - 1u][w];
    inv->tx_dirty_stack[prev_depth - 1u][w] = (uint64_t)0u;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_tx_take_locked_destroy(
    cfc_room_db_t *db, void **out_copy_raw, size_t *out_words) {
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t w;
  size_t words;
  int has_dirty;
  void *copy_raw;
  uint64_t *dirty_copy;

  inv = &db->invalidation;
  words = inv->bitset_words;
  *out_copy_raw = NULL;
  *out_words = words;

  has_dirty = 0;
  for (w = 0u; w < words; ++w) {
    if (inv->tx_dirty_stack[0][w] != (uint64_t)0u) {
      has_dirty = 1;
      break;
    }
  }
  if (has_dirty == 0) {
    return CFC_OK;
  }

  copy_raw = NULL;
  rc = cfc_alloc_calloc(db->alloc, words, sizeof(uint64_t), &copy_raw);
  if (rc != CFC_OK) {
    for (w = 0u; w < words; ++w) {
      inv->tx_dirty_stack[0][w] = (uint64_t)0u;
    }
    return rc;
  }

  dirty_copy = (uint64_t *)copy_raw;
  for (w = 0u; w < words; ++w) {
    dirty_copy[w] = inv->tx_dirty_stack[0][w];
    inv->tx_dirty_stack[0][w] = (uint64_t)0u;
  }
  *out_copy_raw = copy_raw;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_tx_flush_taken_destroy(
    cfc_room_db_t *db, void **io_copy_raw, size_t words, cfc_error_e prev_err) {
  if (*io_copy_raw == NULL) {
    return prev_err;
  }
  return cfc_room_free_acc_destroy(
      db->alloc, io_copy_raw,
      cfc_room_err_acc_destroy(cfc_room_flush_bits(db, io_copy_raw, words),
                               prev_err));
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_notify_all(cfc_room_db_t *db) {
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t s;
  size_t words;
  void *raw;
  uint64_t *dirty_bits;
  cfc_bool_e is_locked;

  inv = &db->invalidation;
  raw = NULL;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  is_locked = CFC_TRUE;
  if (inv->table_count == 0u) {
    goto cleanup;
  }

  words = inv->bitset_words;
  rc = cfc_alloc_calloc(db->alloc, words, sizeof(uint64_t), &raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  dirty_bits = (uint64_t *)raw;
  for (s = 0u; s < inv->table_count; ++s) {
    dirty_bits[s / 64u] |= (((uint64_t)1u) << (s % 64u));
  }

  is_locked = CFC_FALSE;
  rc = cfc_mutex_unlock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_flush_bits(db, &raw, words);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_unlock_if_held_destroy(db->mutex, is_locked, rc);
  return cfc_room_free_acc_destroy(db->alloc, &raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_db_get_invalidation(
    const cfc_room_db_t *db, cfc_room_invalidation_t **out_inv) {
  if (db == NULL || out_inv == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_inv = (cfc_room_invalidation_t *)(size_t)&db->invalidation;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_register_table(
    cfc_room_db_t *db, const char *table_name, size_t *out_slot) {
  cfc_error_e rc;
  size_t slot;

  if (db == NULL || table_name == NULL || table_name[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  slot = 0u;
  rc = cfc_room_ensure_slot_locked(db, table_name, &slot);
  if (rc != CFC_OK) {
    return cfc_room_mutex_unlock_destroy(db->mutex, rc);
  }
  rc = cfc_mutex_unlock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }
  if (out_slot != NULL) {
    *out_slot = slot;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_register_meta(
    cfc_room_db_t *db, const c_orm_table_meta_t *meta, size_t *out_slot) {
  if (meta == NULL) {
    return CFC_ERR_INVAL;
  }
  return cfc_room_invalidation_register_table(db, meta->name, out_slot);
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_get_table_count(
    const cfc_room_db_t *db, size_t *out_count) {
  if (db == NULL || out_count == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_count = db->invalidation.table_count;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_notify_table(cfc_room_db_t *db, const char *table_name) {
  const char *names[1];
  if (db == NULL || table_name == NULL || table_name[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  names[0] = table_name;
  return cfc_room_invalidation_notify_tables(db, names, 1u);
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_notify_tables(
    cfc_room_db_t *db, const char *const *table_names, size_t num_tables) {
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t i;
  size_t slot;
  size_t words;
  void *slots_raw;
  size_t *slots;
  void *bits_raw;
  uint64_t *dirty_bits;
  cfc_bool_e is_locked;

  if (db == NULL || table_names == NULL) {
    return CFC_ERR_INVAL;
  }
  if (num_tables == 0u) {
    return CFC_OK;
  }
  for (i = 0u; i < num_tables; ++i) {
    if (table_names[i] == NULL || table_names[i][0] == '\0') {
      return CFC_ERR_INVAL;
    }
  }

  slots_raw = NULL;
  bits_raw = NULL;
  is_locked = CFC_FALSE;

  rc = cfc_alloc_calloc(db->alloc, num_tables, sizeof(size_t), &slots_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  slots = (size_t *)slots_raw;

  inv = &db->invalidation;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_locked = CFC_TRUE;

  for (i = 0u; i < num_tables; ++i) {
    slot = 0u;
    rc = cfc_room_ensure_slot_locked(db, table_names[i], &slot);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    slots[i] = slot;
  }

  if (db->tx_depth > 0u) {
    for (i = 0u; i < num_tables; ++i) {
      slot = slots[i];
      inv->tx_dirty_stack[db->tx_depth - 1u][slot / 64u] |=
          (((uint64_t)1u) << (slot % 64u));
    }
    rc = CFC_OK;
    goto cleanup;
  }

  words = inv->bitset_words;
  rc = cfc_alloc_calloc(db->alloc, words, sizeof(uint64_t), &bits_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  dirty_bits = (uint64_t *)bits_raw;
  for (i = 0u; i < num_tables; ++i) {
    slot = slots[i];
    dirty_bits[slot / 64u] |= (((uint64_t)1u) << (slot % 64u));
  }

  is_locked = CFC_FALSE;
  rc = cfc_mutex_unlock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_flush_bits(db, &bits_raw, words);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_room_unlock_if_held_destroy(db->mutex, is_locked, rc);
  rc = cfc_room_free_acc_destroy(db->alloc, &bits_raw, rc);
  return cfc_room_free_acc_destroy(db->alloc, &slots_raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_subscribe(
    cfc_room_db_t *db, const char *const *table_names, size_t num_tables,
    cfc_room_invalidation_cb callback_fn, void *userdata,
    uint64_t *out_sub_id) {
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t i;
  size_t slot;
  size_t words;
  size_t new_cap;
  void *slots_raw;
  size_t *slots;
  void *bits_raw;
  void *obs_raw;
  uint64_t *watch_bits;
  cfc_bool_e is_locked;

  if (out_sub_id == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_sub_id = (uint64_t)0u;
  if (db == NULL || table_names == NULL || num_tables == 0u ||
      callback_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < num_tables; ++i) {
    if (table_names[i] == NULL || table_names[i][0] == '\0') {
      return CFC_ERR_INVAL;
    }
  }

  slots_raw = NULL;
  bits_raw = NULL;
  is_locked = CFC_FALSE;

  rc = cfc_alloc_calloc(db->alloc, num_tables, sizeof(size_t), &slots_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  slots = (size_t *)slots_raw;

  inv = &db->invalidation;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  is_locked = CFC_TRUE;

  for (i = 0u; i < num_tables; ++i) {
    slot = 0u;
    rc = cfc_room_ensure_slot_locked(db, table_names[i], &slot);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    slots[i] = slot;
  }

  words = inv->bitset_words;
  rc = cfc_alloc_calloc(db->alloc, words, sizeof(uint64_t), &bits_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  watch_bits = (uint64_t *)bits_raw;
  for (i = 0u; i < num_tables; ++i) {
    slot = slots[i];
    watch_bits[slot / 64u] |= (((uint64_t)1u) << (slot % 64u));
  }

  if (inv->observer_count == inv->observer_cap) {
    new_cap = (inv->observer_cap == 0u) ? 4u : (inv->observer_cap * 2u);
    rc = cfc_alloc_realloc(db->alloc, inv->observers,
                           new_cap * sizeof(cfc_room_observer_t), &obs_raw);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    inv->observers = (cfc_room_observer_t *)obs_raw;
    inv->observer_cap = new_cap;
  }

  inv->observers[inv->observer_count].sub_id = inv->next_sub_id;
  inv->observers[inv->observer_count].watch_bits = watch_bits;
  inv->observers[inv->observer_count].word_count = words;
  inv->observers[inv->observer_count].callback_fn = callback_fn;
  inv->observers[inv->observer_count].userdata = userdata;
  *out_sub_id = inv->next_sub_id;
  inv->next_sub_id += (uint64_t)1u;
  inv->observer_count += 1u;
  bits_raw = NULL;
  rc = CFC_OK;

cleanup:
  rc = cfc_room_unlock_if_held_destroy(db->mutex, is_locked, rc);
  rc = cfc_room_free_acc_destroy(db->alloc, &bits_raw, rc);
  return cfc_room_free_acc_destroy(db->alloc, &slots_raw, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_unsubscribe(cfc_room_db_t *db,
                                                             uint64_t sub_id) {
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t i;
  size_t j;
  void *bits_raw;

  if (db == NULL || sub_id == (uint64_t)0u) {
    return CFC_ERR_INVAL;
  }
  inv = &db->invalidation;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  for (i = 0u; i < inv->observer_count; ++i) {
    if (inv->observers[i].sub_id == sub_id) {
      bits_raw = (void *)inv->observers[i].watch_bits;
      for (j = i + 1u; j < inv->observer_count; ++j) {
        inv->observers[j - 1u] = inv->observers[j];
      }
      inv->observer_count -= 1u;
      return cfc_room_free_acc_destroy(db->alloc, &bits_raw,
                                       cfc_mutex_unlock(db->mutex));
    }
  }

  return cfc_room_mutex_unlock_destroy(db->mutex, CFC_ERR_NOT_FOUND);
}

CFC_NO_DISCARD cfc_error_e cfc_room_invalidation_get_table_signal(
    cfc_room_db_t *db, const char *table_name,
    cfc_signal_t **out_version_signal) {
#ifdef CFC_NO_SIGNALS
  if (out_version_signal != NULL) {
    *out_version_signal = NULL;
  }
  if (db == NULL || table_name == NULL || table_name[0] == '\0' ||
      out_version_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  return CFC_ERR_UNSUPPORTED;
#else
  struct cfc_room_invalidation *inv;
  cfc_error_e rc;
  size_t slot;
  cfc_signal_payload_u init_val;
  cfc_signal_options_t sig_opts;

  if (out_version_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_version_signal = NULL;
  if (db == NULL || table_name == NULL || table_name[0] == '\0') {
    return CFC_ERR_INVAL;
  }

  inv = &db->invalidation;
  rc = cfc_mutex_lock(db->mutex);
  if (rc != CFC_OK) {
    return rc;
  }

  slot = 0u;
  rc = cfc_room_ensure_slot_locked(db, table_name, &slot);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (inv->tables[slot].version_signal == NULL) {
    memset(&init_val, 0, sizeof(init_val));
    init_val.i64_val = inv->tables[slot].version;
    memset(&sig_opts, 0, sizeof(sig_opts));
    sig_opts.alloc = db->alloc;
    sig_opts.sync_mode = db->sync_mode;
    rc = cfc_signal_create_in_graph(db->signal_graph, init_val,
                                    CFC_SIGNAL_TYPE_INT64, &sig_opts,
                                    &inv->tables[slot].version_signal);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }
  *out_version_signal = inv->tables[slot].version_signal;

cleanup:
  return cfc_room_mutex_unlock_destroy(db->mutex, rc);
#endif
}
