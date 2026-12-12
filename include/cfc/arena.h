/**
 * @file arena.h
 * @brief Hierarchical aligned bump arena allocator with savepoints and
 * cfc_allocator_t vtable adapter.
 */

#ifndef CFC_ARENA_H
#define CFC_ARENA_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Lightweight value-type snapshot capturing an arena's bump cursor.
 */
typedef struct cfc_arena_savepoint {
  /** @brief Index of the active block at the time the savepoint was recorded.
   */
  size_t block_index;
  /** @brief Byte offset within the active block at savepoint creation. */
  size_t offset;
} cfc_arena_savepoint_t;

/**
 * @brief Creates a new hierarchical bump arena backed by backing (or default).
 * @param backing Optional backing allocator (NULL uses active default
 * allocator).
 * @param block_size Default block capacity in bytes (0 defaults to 4096 bytes).
 * @param out_arena Non-NULL output pointer receiving the created arena handle.
 * @return CFC_OK on success, CFC_ERR_INVAL if out_arena is NULL, or
 * CFC_ERR_NOMEM on allocation failure.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_arena_create(
    const cfc_allocator_t *backing, size_t block_size, cfc_arena_t **out_arena);

/**
 * @brief Allocates power-of-two aligned uninitialized bytes from an arena.
 * @param arena Non-NULL arena handle.
 * @param size Number of bytes to allocate (0 allocates 1 byte).
 * @param alignment Power-of-two byte alignment (must be >= 1).
 * @param out_ptr Non-NULL output pointer receiving the aligned slice.
 * @return CFC_OK on success, CFC_ERR_INVAL on NULL args or non-power-of-two
 * alignment, CFC_ERR_OVERFLOW on size overflow, or CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_arena_alloc(cfc_arena_t *arena,
                                                      size_t size,
                                                      size_t alignment,
                                                      void **out_ptr);

/**
 * @brief Allocates power-of-two aligned zero-initialized array bytes from
 * arena.
 * @param arena Non-NULL arena handle.
 * @param count Number of elements to allocate.
 * @param size Byte size of each element.
 * @param alignment Power-of-two byte alignment (must be >= 1).
 * @param out_ptr Non-NULL output pointer receiving the zeroed aligned slice.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW if count * size overflows,
 * CFC_ERR_INVAL on invalid args, or CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_arena_calloc(cfc_arena_t *arena,
                                                       size_t count,
                                                       size_t size,
                                                       size_t alignment,
                                                       void **out_ptr);

/**
 * @brief Rewinds an arena to empty while retaining its initial block for reuse.
 * @param arena Non-NULL arena handle to reset.
 * @return CFC_OK on success, or CFC_ERR_INVAL if arena is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_arena_reset(cfc_arena_t *arena);

/**
 * @brief Captures a savepoint representing the arena's current bump position.
 * @param arena Non-NULL arena handle.
 * @param out_sp Non-NULL output pointer receiving the savepoint snapshot.
 * @return CFC_OK on success, or CFC_ERR_INVAL if arena or out_sp is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_arena_save(cfc_arena_t *arena, cfc_arena_savepoint_t *out_sp);

/**
 * @brief Restores an arena back to a previously captured savepoint.
 * @param arena Non-NULL arena handle.
 * @param sp Savepoint snapshot previously obtained from cfc_arena_save.
 * @return CFC_OK on success, or CFC_ERR_INVAL if arena is NULL or sp exceeds
 * current arena bounds.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_arena_restore(cfc_arena_t *arena, cfc_arena_savepoint_t sp);

/**
 * @brief Destroys an arena, freeing all blocks, and sets *arena = NULL.
 * @param arena Non-NULL address of an arena handle pointer (*arena may be
 * NULL).
 * @return CFC_OK on success, or CFC_ERR_INVAL if arena is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_arena_destroy(cfc_arena_t **arena);

/**
 * @brief Populates a cfc_allocator_t vtable backed by the given arena.
 * @param arena Non-NULL arena handle (must outlive uses of out_alloc).
 * @param out_alloc Non-NULL output vtable (free_fn is a safe no-op; realloc_fn
 * allocates a fresh slice and copies previous contents).
 * @return CFC_OK on success, or CFC_ERR_INVAL if arena or out_alloc is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_arena_as_allocator(cfc_arena_t *arena, cfc_allocator_t *out_alloc);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ARENA_H */
