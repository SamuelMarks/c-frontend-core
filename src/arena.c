/**
 * @file arena.c
 * @brief Hierarchical aligned bump arena allocator with savepoint support and
 * cfc_allocator_t vtable adapter.
 */

/* clang-format off */
#include <string.h>
#include "cfc/arena.h"
/* clang-format on */

/** @brief Default block byte capacity when block_size == 0 is passed. */
#define CFC_ARENA_DEFAULT_BLOCK_SIZE ((size_t)4096)

/** @brief Initial dynamic block descriptor array capacity. */
#define CFC_ARENA_INITIAL_BLOCK_CAP ((size_t)4)

/** @brief Default alignment used by cfc_arena_as_allocator callbacks. */
#define CFC_ARENA_ADAPTER_ALIGN ((size_t)8)

/**
 * @brief Single contiguous memory block managed by a cfc_arena_t.
 */
typedef struct cfc_arena_block {
  /** @brief Base pointer to allocated block byte buffer. */
  uint8_t *data;
  /** @brief Total byte capacity of data. */
  size_t capacity;
  /** @brief Current bump offset within data. */
  size_t used;
} cfc_arena_block_t;

/**
 * @brief Prefix size header prepended to allocations made via
 * cfc_arena_as_allocator so realloc_fn can copy exact byte lengths.
 */
typedef union cfc_arena_slice_hdr {
  /** @brief Byte length of the user payload immediately following this header.
   */
  size_t payload_size;
  /** @brief Alignment padding member ensuring 8-byte alignment. */
  double align_pad;
} cfc_arena_slice_hdr_u;

/**
 * @brief Internal representation of a hierarchical bump arena.
 */
struct cfc_arena {
  /** @brief Non-zero when custom_backing was supplied at creation time. */
  int has_custom_backing;
  /** @brief Custom backing allocator vtable (used when has_custom_backing !=
   * 0). */
  cfc_allocator_t custom_backing;
  /** @brief Dynamic array of owned memory blocks. */
  cfc_arena_block_t *blocks;
  /** @brief Number of initialized blocks in blocks[]. */
  size_t block_count;
  /** @brief Allocated element capacity of blocks[]. */
  size_t block_cap;
  /** @brief Index of currently active bump block in blocks[]. */
  size_t current_block;
  /** @brief Default byte capacity for newly grown regular blocks. */
  size_t default_block_size;
};

/**
 * @brief Appends a newly allocated block of at least min_cap bytes to arena.
 * @param arena Non-NULL arena instance.
 * @param min_cap Minimum required byte capacity for the new block.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW on size overflow, or
 * CFC_ERR_NOMEM on allocation failure.
 */
static CFC_NO_DISCARD cfc_error_e cfc_arena_push_block(cfc_arena_t *arena,
                                                       size_t min_cap) {
  cfc_error_e rc;
  const cfc_allocator_t *backing;
  size_t new_block_cap;
  size_t alloc_cap;
  void *new_arr;
  void *buf;

  backing = arena->has_custom_backing ? &arena->custom_backing : NULL;
  if (arena->block_count == arena->block_cap) {
    new_block_cap = arena->block_cap * 2;
    rc = cfc_alloc_realloc(backing, arena->blocks,
                           new_block_cap * sizeof(cfc_arena_block_t), &new_arr);
    if (rc != CFC_OK) {
      return rc;
    }
    arena->blocks = (cfc_arena_block_t *)new_arr;
    arena->block_cap = new_block_cap;
  }

  alloc_cap = (min_cap > arena->default_block_size) ? min_cap
                                                    : arena->default_block_size;
  rc = cfc_alloc_malloc(backing, alloc_cap, &buf);
  if (rc != CFC_OK) {
    return rc;
  }

  arena->blocks[arena->block_count].data = (uint8_t *)buf;
  arena->blocks[arena->block_count].capacity = alloc_cap;
  arena->blocks[arena->block_count].used = 0;
  arena->current_block = arena->block_count;
  arena->block_count += 1;
  return CFC_OK;
}

/**
 * @brief Adapter malloc_fn allocating from an underlying cfc_arena_t.
 * @param ctx Pointer to the backing cfc_arena_t.
 * @param size Requested payload size in bytes.
 * @param out_ptr Output pointer receiving payload address.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW, or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_arena_adapter_malloc_cb(void *ctx,
                                                              size_t size,
                                                              void **out_ptr) {
  cfc_error_e rc;
  cfc_arena_t *arena;
  void *raw;
  cfc_arena_slice_hdr_u *hdr;

  arena = (cfc_arena_t *)ctx;
  if (size > ((size_t)-1) - sizeof(cfc_arena_slice_hdr_u)) {
    return CFC_ERR_OVERFLOW;
  }
  rc = cfc_arena_alloc(arena, sizeof(cfc_arena_slice_hdr_u) + size,
                       CFC_ARENA_ADAPTER_ALIGN, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  hdr = (cfc_arena_slice_hdr_u *)raw;
  hdr->payload_size = size;
  *out_ptr = (void *)(hdr + 1);
  return CFC_OK;
}

/**
 * @brief Adapter realloc_fn allocating a fresh slice from cfc_arena_t and
 * copying previous payload bytes.
 * @param ctx Pointer to the backing cfc_arena_t.
 * @param ptr Existing non-NULL payload pointer allocated by adapter.
 * @param new_size Requested new payload size in bytes.
 * @param out_ptr Output pointer receiving new payload address.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW, or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_arena_adapter_realloc_cb(void *ctx,
                                                               void *ptr,
                                                               size_t new_size,
                                                               void **out_ptr) {
  cfc_error_e rc;
  const cfc_arena_slice_hdr_u *old_hdr;
  size_t copy_bytes;
  void *new_ptr;

  rc = cfc_arena_adapter_malloc_cb(ctx, new_size, &new_ptr);
  if (rc != CFC_OK) {
    return rc;
  }
  old_hdr = ((const cfc_arena_slice_hdr_u *)ptr) - 1;
  copy_bytes =
      (old_hdr->payload_size < new_size) ? old_hdr->payload_size : new_size;
  memcpy(new_ptr, ptr, copy_bytes);
  *out_ptr = new_ptr;
  return CFC_OK;
}

/**
 * @brief Adapter free_fn acting as a deterministic safe no-op for arenas.
 * @param ctx Unused arena pointer.
 * @param ptr Unused allocation pointer.
 * @return CFC_OK always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_arena_adapter_free_cb(void *ctx,
                                                            void *ptr) {
  return (cfc_error_e)((int)CFC_OK + ((ctx == ptr) * 0));
}

/**
 * @brief Preserves the earliest non-OK `cfc_error_e` encountered during arena
 * cleanup.
 * @param next_err Newly observed cleanup error code.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise `next_err`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_arena_err_acc_destroy(cfc_error_e next_err, cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

/**
 * @brief Frees `*ptr_ref` via `backing` (if non-NULL), clears `*ptr_ref =
 * NULL`, and preserves `prev_err`.
 * @param backing Optional backing allocator (NULL uses default allocator).
 * @param ptr_ref Non-NULL address of pointer to release.
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` if non-OK, otherwise result of `cfc_alloc_free_ptr`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_arena_free_acc_destroy(
    const cfc_allocator_t *backing, void **ptr_ref, cfc_error_e prev_err) {
  void *raw;
  raw = *ptr_ref;
  *ptr_ref = NULL;
  return cfc_arena_err_acc_destroy(cfc_alloc_free_ptr(backing, raw), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_arena_create(const cfc_allocator_t *backing,
                                            size_t block_size,
                                            cfc_arena_t **out_arena) {
  cfc_error_e rc;
  void *raw_arena;
  void *raw_blocks;
  void *first_buf;
  cfc_arena_t *arena;
  size_t eff_block_size;

  if (out_arena == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_arena = NULL;

  if (backing != NULL) {
    if (backing->malloc_fn == NULL || backing->realloc_fn == NULL ||
        backing->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }

  eff_block_size =
      (block_size == 0) ? CFC_ARENA_DEFAULT_BLOCK_SIZE : block_size;

  raw_arena = NULL;
  raw_blocks = NULL;
  first_buf = NULL;

  rc = cfc_alloc_malloc(backing, sizeof(cfc_arena_t), &raw_arena);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_alloc_malloc(backing,
                        CFC_ARENA_INITIAL_BLOCK_CAP * sizeof(cfc_arena_block_t),
                        &raw_blocks);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_alloc_malloc(backing, eff_block_size, &first_buf);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  arena = (cfc_arena_t *)raw_arena;
  if (backing != NULL) {
    arena->has_custom_backing = 1;
    arena->custom_backing = *backing;
  } else {
    arena->has_custom_backing = 0;
    memset(&arena->custom_backing, 0, sizeof(arena->custom_backing));
  }
  arena->blocks = (cfc_arena_block_t *)raw_blocks;
  arena->blocks[0].data = (uint8_t *)first_buf;
  arena->blocks[0].capacity = eff_block_size;
  arena->blocks[0].used = 0;
  arena->block_count = 1;
  arena->block_cap = CFC_ARENA_INITIAL_BLOCK_CAP;
  arena->current_block = 0;
  arena->default_block_size = eff_block_size;

  *out_arena = arena;
  return CFC_OK;

cleanup:
  rc = cfc_arena_free_acc_destroy(backing, &first_buf, rc);
  rc = cfc_arena_free_acc_destroy(backing, &raw_blocks, rc);
  return cfc_arena_free_acc_destroy(backing, &raw_arena, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_arena_alloc(cfc_arena_t *arena, size_t size,
                                           size_t alignment, void **out_ptr) {
  cfc_error_e rc;
  size_t actual_size;
  size_t mask;
  size_t idx;
  cfc_arena_block_t *blk;
  size_t base_addr;
  size_t cur_addr;
  size_t rem;
  size_t pad;
  size_t max_needed;

  if (arena == NULL || out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ptr = NULL;
  if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
    return CFC_ERR_INVAL;
  }

  actual_size = (size == 0) ? 1 : size;
  mask = alignment - 1;
  if (actual_size > ((size_t)-1) - mask) {
    return CFC_ERR_OVERFLOW;
  }
  max_needed = actual_size + mask;

  /* Scan from current_block through any retained blocks before growing */
  idx = arena->current_block;
  while (idx < arena->block_count) {
    blk = &arena->blocks[idx];
    base_addr = (size_t)blk->data;
    cur_addr = base_addr + blk->used;
    rem = cur_addr & mask;
    pad = (rem == 0) ? 0 : (alignment - rem);
    if (pad <= blk->capacity - blk->used &&
        actual_size <= blk->capacity - blk->used - pad) {
      blk->used += pad;
      *out_ptr = (void *)(blk->data + blk->used);
      blk->used += actual_size;
      arena->current_block = idx;
      return CFC_OK;
    }
    idx += 1;
  }

  rc = cfc_arena_push_block(arena, max_needed);
  if (rc != CFC_OK) {
    return rc;
  }

  blk = &arena->blocks[arena->current_block];
  base_addr = (size_t)blk->data;
  rem = base_addr & mask;
  pad = (rem == 0) ? 0 : (alignment - rem);
  blk->used = pad + actual_size;
  *out_ptr = (void *)(blk->data + pad);
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_arena_calloc(cfc_arena_t *arena, size_t count,
                                            size_t size, size_t alignment,
                                            void **out_ptr) {
  cfc_error_e rc;
  size_t total;
  void *ptr;

  if (arena == NULL || out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ptr = NULL;
  if (size != 0 && count > ((size_t)-1) / size) {
    return CFC_ERR_OVERFLOW;
  }
  total = count * size;
  if (total == 0) {
    total = 1;
  }
  rc = cfc_arena_alloc(arena, total, alignment, &ptr);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(ptr, 0, total);
  *out_ptr = ptr;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_arena_reset(cfc_arena_t *arena) {
  size_t i;
  if (arena == NULL) {
    return CFC_ERR_INVAL;
  }
  for (i = 0; i < arena->block_count; ++i) {
    arena->blocks[i].used = 0;
  }
  arena->current_block = 0;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_arena_save(cfc_arena_t *arena,
                                          cfc_arena_savepoint_t *out_sp) {
  if (arena == NULL || out_sp == NULL) {
    return CFC_ERR_INVAL;
  }
  out_sp->block_index = arena->current_block;
  out_sp->offset = arena->blocks[arena->current_block].used;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_arena_restore(cfc_arena_t *arena,
                                             cfc_arena_savepoint_t sp) {
  size_t i;
  if (arena == NULL) {
    return CFC_ERR_INVAL;
  }
  if (sp.block_index > arena->current_block) {
    return CFC_ERR_INVAL;
  }
  if (sp.block_index == arena->current_block &&
      sp.offset > arena->blocks[sp.block_index].used) {
    return CFC_ERR_INVAL;
  }
  if (sp.offset > arena->blocks[sp.block_index].capacity) {
    return CFC_ERR_INVAL;
  }
  for (i = sp.block_index + 1; i < arena->block_count; ++i) {
    arena->blocks[i].used = 0;
  }
  arena->blocks[sp.block_index].used = sp.offset;
  arena->current_block = sp.block_index;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_arena_destroy(cfc_arena_t **arena) {
  cfc_error_e rc;
  cfc_arena_t *inst;
  int has_backing;
  cfc_allocator_t backing_copy;
  const cfc_allocator_t *backing_ptr;
  void *blk_data;
  void *blk_arr;
  void *raw_inst;
  size_t i;

  if (arena == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *arena;
  if (inst == NULL) {
    return CFC_OK;
  }
  *arena = NULL;

  has_backing = inst->has_custom_backing;
  backing_copy = inst->custom_backing;
  backing_ptr = has_backing ? &backing_copy : NULL;

  rc = CFC_OK;
  for (i = 0; i < inst->block_count; ++i) {
    blk_data = inst->blocks[i].data;
    inst->blocks[i].data = NULL;
    rc = cfc_arena_free_acc_destroy(backing_ptr, &blk_data, rc);
  }

  inst->block_count = 0;
  blk_arr = inst->blocks;
  inst->blocks = NULL;
  rc = cfc_arena_free_acc_destroy(backing_ptr, &blk_arr, rc);

  raw_inst = inst;
  return cfc_arena_free_acc_destroy(backing_ptr, &raw_inst, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_arena_as_allocator(cfc_arena_t *arena,
                                                  cfc_allocator_t *out_alloc) {
  if (arena == NULL || out_alloc == NULL) {
    return CFC_ERR_INVAL;
  }
  out_alloc->ctx = (void *)arena;
  out_alloc->malloc_fn = cfc_arena_adapter_malloc_cb;
  out_alloc->realloc_fn = cfc_arena_adapter_realloc_cb;
  out_alloc->free_fn = cfc_arena_adapter_free_cb;
  return CFC_OK;
}
