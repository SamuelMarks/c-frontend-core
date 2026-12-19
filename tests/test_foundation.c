/**
 * @file test_foundation.c
 * @brief Exhaustive greatest.h unit & OOM/fault-injection branch tests for
 * Phase 2 Core Foundation (error, memory, arena, string_safe, sync).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "c_abstract_http/http_types.h"
#include "cfs/cfs.h"
#include "cfc/cfc.h"
#include "test_oom_common.h"
/* clang-format on */

/**
 * @brief Programmable test allocator context tracking call counts and injected
 * malloc/realloc/free failures plus optional misalignment offset.
 */
typedef struct test_alloc_ctx {
  /** @brief Number of malloc invocations observed. */
  int malloc_calls;
  /** @brief Number of realloc invocations observed. */
  int realloc_calls;
  /** @brief Number of free invocations observed. */
  int free_calls;
  /** @brief 1-based malloc call index to fail (0 = never fail). */
  int fail_malloc_at;
  /** @brief 1-based realloc call index to fail (0 = never fail). */
  int fail_realloc_at;
  /** @brief 1-based free call index to fail (0 = never fail). */
  int fail_free_at;
  /** @brief When non-zero, returns base + 1 to force unaligned block starts. */
  int force_misaligned;
} test_alloc_ctx_t;

/**
 * @brief Custom test malloc callback supporting deterministic failure & offset.
 * @param ctx Pointer to test_alloc_ctx_t.
 * @param size Requested byte size.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e test_custom_malloc_cb(void *ctx, size_t size,
                                                        void **out_ptr) {
  test_alloc_ctx_t *st;
  uint8_t *raw;
  st = (test_alloc_ctx_t *)ctx;
  st->malloc_calls += 1;
  if (st->fail_malloc_at > 0 && st->malloc_calls == st->fail_malloc_at) {
    return CFC_ERR_NOMEM;
  }
  if (st->force_misaligned != 0) {
    raw = (uint8_t *)malloc(size + 16);
    if (raw == NULL) {
      return CFC_ERR_NOMEM;
    }
    raw[0] = 1;
    *out_ptr = (void *)(raw + 1);
    return CFC_OK;
  }
  raw = (uint8_t *)malloc(size);
  if (raw == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = (void *)raw;
  return CFC_OK;
}

/**
 * @brief Custom test realloc callback supporting deterministic failure.
 * @param ctx Pointer to test_alloc_ctx_t.
 * @param ptr Existing pointer.
 * @param new_size New byte size.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e test_custom_realloc_cb(void *ctx, void *ptr,
                                                         size_t new_size,
                                                         void **out_ptr) {
  test_alloc_ctx_t *st;
  void *res;
  st = (test_alloc_ctx_t *)ctx;
  st->realloc_calls += 1;
  if (st->fail_realloc_at > 0 && st->realloc_calls == st->fail_realloc_at) {
    return CFC_ERR_NOMEM;
  }
  res = realloc(ptr, new_size);
  if (res == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = res;
  return CFC_OK;
}

/**
 * @brief Custom test free callback supporting deterministic failure & offset.
 * @param ctx Pointer to test_alloc_ctx_t.
 * @param ptr Pointer to free.
 * @return CFC_OK or CFC_ERR_IO.
 */
static CFC_NO_DISCARD cfc_error_e test_custom_free_cb(void *ctx, void *ptr) {
  test_alloc_ctx_t *st;
  uint8_t *raw;
  st = (test_alloc_ctx_t *)ctx;
  st->free_calls += 1;
  if (st->fail_free_at > 0 && st->free_calls == st->fail_free_at) {
    if (st->force_misaligned != 0) {
      raw = ((uint8_t *)ptr) - 1;
      free(raw);
    } else {
      free(ptr);
    }
    return CFC_ERR_IO;
  }
  if (st->force_misaligned != 0) {
    raw = ((uint8_t *)ptr) - 1;
    free(raw);
  } else {
    free(ptr);
  }
  return CFC_OK;
}

/**
 * @brief Sample task state for UI dispatcher unit tests.
 */
typedef struct test_dispatch_state {
  /** @brief Incremented each time task runs. */
  int run_count;
  /** @brief Incremented each time custom dispatcher wrapper runs. */
  int wrapper_count;
  /** @brief Error code task should return. */
  cfc_error_e return_code;
} test_dispatch_state_t;

/**
 * @brief Sample UI task callback returning configured cfc_error_e.
 * @param task_arg Pointer to test_dispatch_state_t.
 * @return Configured error code.
 */
static CFC_NO_DISCARD cfc_error_e test_ui_task_cb(void *task_arg) {
  test_dispatch_state_t *st;
  st = (test_dispatch_state_t *)task_arg;
  st->run_count += 1;
  return st->return_code;
}

/**
 * @brief Custom UI dispatcher wrapper forwarding task execution.
 * @param task Task callback.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to test_dispatch_state_t.
 * @return Percolated task return code.
 */
static CFC_NO_DISCARD cfc_error_e
test_ui_dispatcher_cb(cfc_dispatch_task_fn task, void *task_arg, void *ui_ctx) {
  test_dispatch_state_t *ctx_st;
  ctx_st = (test_dispatch_state_t *)ui_ctx;
  ctx_st->wrapper_count += 1;
  return task(task_arg);
}

/** @brief Tests cfc_version_string and every cfc_error_string enumerator. */
TEST test_error_strings_and_version(void) {
  cfc_error_e rc;
  const char *str;
  int code;

  rc = cfc_version_string(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  str = NULL;
  rc = cfc_version_string(&str);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("0.1.0", str);

  rc = cfc_error_string(CFC_OK, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  for (code = 0; code <= (int)CFC_ERR_UNSUPPORTED + 2; ++code) {
    str = NULL;
    rc = cfc_error_string((cfc_error_e)code, &str);
    ASSERT_EQ(CFC_OK, rc);
    ASSERT(str != NULL);
    ASSERT(strlen(str) > 0);
  }
  rc = cfc_error_string((cfc_error_e)999, &str);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("Unknown error", str);
  PASS();
}

/** @brief Tests upstream error translators (ORM, HTTP, CFS). */
TEST test_upstream_error_translators(void) {
  cfc_error_e rc;
  cfc_error_e mapped;
  int i;
  static const int http_errs[] = {
      C_ABSTRACT_HTTP_ERR_INVAL,     C_ABSTRACT_HTTP_ERR_NOMEM,
      C_ABSTRACT_HTTP_ERR_SSE_OOM,   C_ABSTRACT_HTTP_ERR_NOTSUP,
      C_ABSTRACT_HTTP_ERR_CANCELED,  C_ABSTRACT_HTTP_ERR_LOOP,
      C_ABSTRACT_HTTP_ERR_SSE_PARSE, C_ABSTRACT_HTTP_ERR_WS_FRAMING,
      C_ABSTRACT_HTTP_ERR_MSGSIZE,   C_ABSTRACT_HTTP_ERR_ACCES,
      C_ABSTRACT_HTTP_ERR_EXIST,     C_ABSTRACT_HTTP_ERR_IO,
      C_ABSTRACT_HTTP_ERR_TIMEOUT,   -9999};

  rc = cfc_error_from_orm(0, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  for (i = 0; i <= 35; ++i) {
    rc = cfc_error_from_orm(i, &mapped);
    ASSERT_EQ(CFC_OK, rc);
    if (i == 0) {
      ASSERT_EQ(CFC_OK, mapped);
    } else {
      ASSERT(mapped != CFC_OK);
    }
  }

  rc = cfc_error_from_http(0, 200, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  for (i = 0; i < (int)(sizeof(http_errs) / sizeof(http_errs[0])); ++i) {
    rc = cfc_error_from_http(http_errs[i], 200, &mapped);
    ASSERT_EQ(CFC_OK, rc);
    ASSERT(mapped != CFC_OK);
  }

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 0, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_OK, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 200, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_OK, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 304, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_OK, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 100, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 400, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 401, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_AUTH, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 403, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_AUTH, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 404, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_NOT_FOUND, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 409, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_CONFLICT, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 412, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_CONFLICT, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 422, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_VALIDATION, mapped);

  rc = cfc_error_from_http(C_ABSTRACT_HTTP_SUCCESS, 503, &mapped);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, mapped);

  rc = cfc_error_from_cfs(0, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  for (i = 0; i <= (int)cfs_errc_unknown_error + 2; ++i) {
    rc = cfc_error_from_cfs(i, &mapped);
    ASSERT_EQ(CFC_OK, rc);
    if (i == (int)cfs_errc_success) {
      ASSERT_EQ(CFC_OK, mapped);
    } else {
      ASSERT(mapped != CFC_OK);
    }
  }
  PASS();
}

/** @brief Tests default/custom allocator vtables, overflow, and OOM mocks. */
TEST test_memory_allocator_and_oom(void) {
  cfc_error_e rc;
  cfc_allocator_t def_alloc;
  cfc_allocator_t bad_alloc;
  cfc_allocator_t custom_alloc;
  test_alloc_ctx_t ctx;
  void *p1;
  void *p2;

  rc = cfc_allocator_get_default(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_allocator_get_default(&def_alloc);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(def_alloc.malloc_fn != NULL);

  memset(&bad_alloc, 0, sizeof(bad_alloc));
  rc = cfc_allocator_set_default(&bad_alloc);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_alloc.malloc_fn = def_alloc.malloc_fn;
  rc = cfc_allocator_set_default(&bad_alloc);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_alloc.realloc_fn = def_alloc.realloc_fn;
  rc = cfc_allocator_set_default(&bad_alloc);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Test NULL vtable members passed directly to cfc_alloc_* */
  memset(&bad_alloc, 0, sizeof(bad_alloc));
  rc = cfc_alloc_malloc(&bad_alloc, 8, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_alloc_malloc(NULL, 8, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  p1 = NULL;
  rc = cfc_malloc(0, &p1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(p1 != NULL);

  rc = cfc_alloc_realloc(&bad_alloc, p1, 16, &p2);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_alloc_realloc(NULL, p1, 16, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_realloc(p1, 0, &p2);
  ASSERT_EQ(CFC_OK, rc);
  p1 = p2;

  rc = cfc_realloc(p1, 32, &p2);
  ASSERT_EQ(CFC_OK, rc);
  p1 = p2;

  rc = cfc_alloc_free_ptr(&bad_alloc, p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_free(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(p1 == NULL);

  rc = cfc_free_ptr(NULL);
  ASSERT_EQ(CFC_OK, rc);

  /* realloc with NULL ptr acts like malloc */
  rc = cfc_realloc(NULL, 16, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free_ptr(p1);
  ASSERT_EQ(CFC_OK, rc);

  /* calloc edge cases: NULL out, overflow, zero count, zero size, normal */
  rc = cfc_calloc(4, 4, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_calloc(((size_t)-1) / 2 + 2, 4, &p1);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);

  rc = cfc_calloc(0, 8, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_calloc(8, 0, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_calloc(4, 8, &p1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(((unsigned char *)p1)[0] == 0);
  ASSERT(((unsigned char *)p1)[31] == 0);
  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_OK, rc);

  /* Custom default allocator & failing free_fn percolation */
  memset(&ctx, 0, sizeof(ctx));
  custom_alloc.ctx = &ctx;
  custom_alloc.malloc_fn = test_custom_malloc_cb;
  custom_alloc.realloc_fn = test_custom_realloc_cb;
  custom_alloc.free_fn = test_custom_free_cb;

  rc = cfc_allocator_set_default(&custom_alloc);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_malloc(24, &p1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, ctx.malloc_calls);

  ctx.fail_free_at = 1;
  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_ERR_IO, rc);
  ASSERT(p1 != NULL);

  rc = cfc_allocator_set_default(NULL);
  ASSERT_EQ(CFC_OK, rc);

  /* OOM mock countdown tests */
  rc = cfc_mock_alloc_set(1, -1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_mock_alloc_set(0, -5);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_calloc(2, 8, &p1);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);

  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_malloc(16, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_malloc(16, &p2);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);

  /* Realloc mock countdown: allow 1 realloc, fail 2nd (including &p1 alias) */
  rc = cfc_mock_alloc_set(1, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_realloc(p1, 32, &p2);
  ASSERT_EQ(CFC_OK, rc);
  p1 = p2;
  rc = cfc_realloc(p1, 64, &p1);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT(p1 != NULL);

  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_free(&p1);
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Tests hierarchical bump arena growth, alignment, savepoints & OOM. */
TEST test_arena_lifecycle_and_branches(void) {
  cfc_error_e rc;
  cfc_arena_t *arena;
  cfc_arena_savepoint_t sp;
  cfc_arena_savepoint_t bad_sp;
  cfc_allocator_t arena_alloc;
  cfc_allocator_t bad_backing;
  cfc_allocator_t custom_backing;
  test_alloc_ctx_t ctx;
  void *p1;
  void *p2;
  void *p3;
  int i;

  /* Invalid arguments */
  rc = cfc_arena_create(NULL, 64, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  memset(&bad_backing, 0, sizeof(bad_backing));
  rc = cfc_arena_create(&bad_backing, 64, &arena);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_backing.malloc_fn = test_custom_malloc_cb;
  rc = cfc_arena_create(&bad_backing, 64, &arena);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_backing.realloc_fn = test_custom_realloc_cb;
  rc = cfc_arena_create(&bad_backing, 64, &arena);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_arena_alloc(NULL, 8, 8, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_calloc(NULL, 2, 4, 8, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_reset(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_save(NULL, &sp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  sp.block_index = 0;
  sp.offset = 0;
  rc = cfc_arena_restore(NULL, sp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  arena = NULL;
  rc = cfc_arena_destroy(&arena);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_as_allocator(NULL, &arena_alloc);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* OOM faults during cfc_arena_create (3 mallocs: struct, blocks[], buf0) */
  for (i = 0; i < 3; ++i) {
    rc = cfc_mock_alloc_set(1, i);
    ASSERT_EQ(CFC_OK, rc);
    rc = cfc_arena_create(NULL, 0, &arena);
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Cleanup free failures during cfc_arena_create preserve CFC_ERR_NOMEM and
   * still free all preceding allocations */
  memset(&ctx, 0, sizeof(ctx));
  ctx.fail_malloc_at = 2;
  ctx.fail_free_at = 1;
  custom_backing.ctx = &ctx;
  custom_backing.malloc_fn = test_custom_malloc_cb;
  custom_backing.realloc_fn = test_custom_realloc_cb;
  custom_backing.free_fn = test_custom_free_cb;
  rc = cfc_arena_create(&custom_backing, 32, &arena);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT_EQ(1, ctx.free_calls);

  memset(&ctx, 0, sizeof(ctx));
  ctx.fail_malloc_at = 3;
  ctx.fail_free_at = 1;
  rc = cfc_arena_create(&custom_backing, 32, &arena);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT_EQ(2, ctx.free_calls);

  memset(&ctx, 0, sizeof(ctx));
  ctx.fail_malloc_at = 3;
  ctx.fail_free_at = 2;
  rc = cfc_arena_create(&custom_backing, 32, &arena);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  ASSERT_EQ(2, ctx.free_calls);

  /* Misaligned backing allocator forces non-zero initial block padding */
  memset(&ctx, 0, sizeof(ctx));
  ctx.force_misaligned = 1;
  rc = cfc_arena_create(&custom_backing, 32, &arena);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_alloc(arena, 8, 16, &p1);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ((size_t)0, ((size_t)p1) & (size_t)15);
  /* Force push_block with misaligned backing buffer */
  rc = cfc_arena_alloc(arena, 28, 16, &p2);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ((size_t)0, ((size_t)p2) & (size_t)15);
  rc = cfc_arena_destroy(&arena);
  ASSERT_EQ(CFC_OK, rc);

  /* Standard arena: block_size = 0 (4096 default), then small block_size = 16
   */
  rc = cfc_arena_create(NULL, 0, &arena);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_alloc(arena, 16, 0, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_alloc(arena, 16, 3, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_alloc(arena, 16, 8, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_alloc(arena, (size_t)-1, 8, &p1);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_arena_calloc(arena, 4, 4, 8, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_calloc(arena, ((size_t)-1) / 2 + 2, 4, 8, &p1);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_arena_calloc(arena, 0, 8, 8, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_calloc(arena, 8, 0, 8, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_calloc(arena, 2, 8, 3, &p1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_save(arena, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_as_allocator(arena, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_arena_destroy(&arena);
  ASSERT_EQ(CFC_OK, rc);

  /* Small 16-byte block arena to exercise multi-block growth > 4 blocks */
  rc = cfc_arena_create(NULL, 16, &arena);
  ASSERT_EQ(CFC_OK, rc);

  /* size == 0 allocates 1 byte -> leaves used = 1, next aligned alloc pads! */
  rc = cfc_arena_alloc(arena, 0, 1, &p1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_save(arena, &sp);
  ASSERT_EQ(CFC_OK, rc);
  /* Restore within the SAME block (sp.block_index == current_block && <= used)
   */
  rc = cfc_arena_alloc(arena, 4, 1, &p2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_restore(arena, sp);
  ASSERT_EQ(CFC_OK, rc);

  /* OOM on push_block buffer malloc when block_count (1) < block_cap (4) */
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_alloc(arena, 64, 8, &p2);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Fill up to used = 15 so remaining = 1, then alignment = 8 needs pad > 1! */
  rc = cfc_arena_alloc(arena, 14, 1, &p2);
  ASSERT_EQ(CFC_OK, rc);
  /* Now capacity - used = 1; requesting alignment 16 triggers pad > rem_cap */
  rc = cfc_arena_alloc(arena, 4, 16, &p3);
  ASSERT_EQ(CFC_OK, rc);

  /* Allocate 6 more blocks (including oversized 64-byte block) to grow cap 4->8
   */
  for (i = 0; i < 6; ++i) {
    rc = cfc_arena_calloc(arena, 1, (i == 3) ? 64 : 14, 8, &p2);
    ASSERT_EQ(CFC_OK, rc);
  }

  /* Invalid savepoint checks */
  bad_sp.block_index = 99;
  bad_sp.offset = 0;
  rc = cfc_arena_restore(arena, bad_sp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_arena_save(arena, &bad_sp);
  ASSERT_EQ(CFC_OK, rc);
  bad_sp.offset += 1;
  rc = cfc_arena_restore(arena, bad_sp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  bad_sp.block_index = 0;
  bad_sp.offset = 9999;
  rc = cfc_arena_restore(arena, bad_sp);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  /* Restore back to block 0 savepoint, then reuse retained blocks (including
   * 64B) */
  rc = cfc_arena_restore(arena, sp);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_alloc(arena, 48, 8, &p2);
  ASSERT_EQ(CFC_OK, rc);

  /* Reset and test cfc_arena_as_allocator (malloc, realloc grow/shrink, free)
   */
  rc = cfc_arena_reset(arena);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_arena_as_allocator(arena, &arena_alloc);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_alloc_malloc(&arena_alloc, 6, &p1);
  ASSERT_EQ(CFC_OK, rc);
  memcpy(p1, "hello", 6);

  rc = cfc_alloc_realloc(&arena_alloc, p1, 12, &p2);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hello", (const char *)p2);

  rc = cfc_alloc_realloc(&arena_alloc, p2, 3, &p3);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(0, memcmp(p3, "hel", 3));

  rc = cfc_alloc_malloc(&arena_alloc, (size_t)-1, &p1);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);

  /* OOM during arena_as_allocator malloc & realloc */
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_alloc_malloc(&arena_alloc, 4096, &p1);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_alloc_realloc(&arena_alloc, p3, 4096, &p1);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_alloc_free(&arena_alloc, &p3);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(p3 == NULL);

  rc = cfc_arena_destroy(&arena);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(arena == NULL);

  /* OOM during blocks[] array realloc (cap 4 -> 8) & destroy free failures */
  for (i = 0; i < 4; ++i) {
    memset(&ctx, 0, sizeof(ctx));
    custom_backing.ctx = &ctx;
    custom_backing.malloc_fn = test_custom_malloc_cb;
    custom_backing.realloc_fn = test_custom_realloc_cb;
    custom_backing.free_fn = test_custom_free_cb;
    if (i == 0) {
      ctx.fail_realloc_at = 1;
    } else {
      ctx.fail_free_at = i;
    }
    rc = cfc_arena_create(&custom_backing, 8, &arena);
    ASSERT_EQ(CFC_OK, rc);
    if (i == 0) {
      rc = cfc_arena_alloc(arena, 8, 1, &p1);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_arena_alloc(arena, 8, 1, &p1);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_arena_alloc(arena, 8, 1, &p1);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_arena_alloc(arena, 8, 1, &p1);
      ASSERT_EQ(CFC_OK, rc);
      rc = cfc_arena_alloc(arena, 8, 1, &p1);
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
      rc = cfc_arena_destroy(&arena);
      ASSERT_EQ(CFC_OK, rc);
    } else {
      rc = cfc_arena_destroy(&arena);
      ASSERT_EQ(CFC_ERR_IO, rc);
      ASSERT(arena == NULL);
      ctx.fail_free_at = 0;
      rc = cfc_arena_destroy(&arena);
      ASSERT_EQ(CFC_OK, rc);
    }
  }
  PASS();
}

/** @brief Tests Safe CRT & bounded C89 string primitives and strdup/strndup. */
TEST test_safe_strings(void) {
  cfc_error_e rc;
  char buf[16];
  char src[16];
  size_t len;
  char *dup;

  /* cfc_memcpy_s */
  rc = cfc_memcpy_s(NULL, sizeof(buf), "abc", 3);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_memcpy_s(buf, sizeof(buf), NULL, 3);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_memcpy_s(buf, 2, "abc", 3);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_memcpy_s(buf, sizeof(buf), "abc", 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_memcpy_s(buf, sizeof(buf), "abc", 4);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("abc", buf);

  /* cfc_strlen_s */
  rc = cfc_strlen_s(NULL, 10, &len);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strlen_s("hello", 10, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strlen_s("hello", 3, &len);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  ASSERT_EQ((size_t)3, len);
  rc = cfc_strlen_s("hello", 10, &len);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ((size_t)5, len);

  /* cfc_strcpy_s */
  rc = cfc_strcpy_s(NULL, sizeof(buf), "hi");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strcpy_s(buf, sizeof(buf), NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strcpy_s(buf, 0, "hi");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  buf[0] = 'X';
  rc = cfc_strcpy_s(buf, 2, "hi");
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  ASSERT_EQ('\0', buf[0]);
  rc = cfc_strcpy_s(buf, sizeof(buf), "hello");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hello", buf);

  /* cfc_strncpy_s */
  rc = cfc_strncpy_s(NULL, sizeof(buf), "hello", 3);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strncpy_s(buf, sizeof(buf), NULL, 3);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strncpy_s(buf, 0, "hello", 3);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strncpy_s(buf, 3, "hello", 3);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  ASSERT_EQ('\0', buf[0]);
  rc = cfc_strncpy_s(buf, sizeof(buf), "hello", 0);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("", buf);
  rc = cfc_strncpy_s(buf, sizeof(buf), "hi", 5);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hi", buf);
  rc = cfc_strncpy_s(buf, sizeof(buf), "hello", 3);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hel", buf);

  /* cfc_strcat_s */
  rc = cfc_strcat_s(NULL, sizeof(buf), "lo");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strcat_s(buf, sizeof(buf), NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strcat_s(buf, 0, "lo");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  memset(src, 'A', 4);
  rc = cfc_strcat_s(src, 4, "B");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strcpy_s(buf, sizeof(buf), "hel");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strcat_s(buf, 5, "lo");
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  rc = cfc_strcat_s(buf, sizeof(buf), "lo!");
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hello!", buf);

  /* cfc_sprintf_s & format macros */
  rc = cfc_sprintf_s(NULL, sizeof(buf), "%s", "x");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_sprintf_s(buf, sizeof(buf), NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_sprintf_s(buf, 0, "%s", "x");
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_sprintf_s(buf, 4, "hello %d", 42);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);
  ASSERT_EQ('\0', buf[0]);
  rc = cfc_sprintf_s(buf, sizeof(buf),
                     CFC_INT32_FMT ":" CFC_INT64_FMT ":" CFC_SIZE_FMT,
                     CFC_CAST_INT32(-7), CFC_CAST_INT64(42), CFC_CAST_SIZE(9));
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("-7:42:9", buf);

  /* cfc_strdup & cfc_strndup */
  rc = cfc_strdup(NULL, NULL, &dup);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strdup(NULL, "abc", NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strndup(NULL, NULL, 3, &dup);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strndup(NULL, "abc", 3, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_strndup(NULL, "abc", (size_t)-1, &dup);
  ASSERT_EQ(CFC_ERR_OVERFLOW, rc);

  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strdup(NULL, "oom", &dup);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_strdup(NULL, "", &dup);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("", dup);
  rc = cfc_free_ptr(dup);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_strdup(NULL, "frontend", &dup);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("frontend", dup);
  rc = cfc_free_ptr(dup);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_strndup(NULL, "frontend", 5, &dup);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("front", dup);
  rc = cfc_free_ptr(dup);
  ASSERT_EQ(CFC_OK, rc);

  rc = cfc_strndup(NULL, "hi", 10, &dup);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_STR_EQ("hi", dup);
  rc = cfc_free_ptr(dup);
  ASSERT_EQ(CFC_OK, rc);
  PASS();
}

/** @brief Tests cfc_mutex_* (single & multi-threaded + fault mocks) & UI
 * dispatch. */
TEST test_sync_and_dispatcher(void) {
  cfc_error_e rc;
  cfc_mutex_t *mtx;
  cfc_mutex_t *mtx2;
  cfc_allocator_t bad_alloc;
  cfc_allocator_t custom_alloc;
  test_alloc_ctx_t ctx;
  cfc_ui_dispatcher_t disp;
  test_dispatch_state_t dst;

  /* Invalid arguments */
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mutex_create((cfc_sync_mode_e)99, NULL, &mtx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  memset(&bad_alloc, 0, sizeof(bad_alloc));
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, &bad_alloc, &mtx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_alloc.malloc_fn = test_custom_malloc_cb;
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, &bad_alloc, &mtx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  bad_alloc.realloc_fn = test_custom_realloc_cb;
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, &bad_alloc, &mtx);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  rc = cfc_mutex_lock(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mutex_unlock(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mutex_destroy(NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  mtx = NULL;
  rc = cfc_mutex_destroy(&mtx);
  ASSERT_EQ(CFC_OK, rc);

  /* OOM on wrapper struct allocation */
  rc = cfc_mock_alloc_set(1, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, NULL, &mtx);
  ASSERT_EQ(CFC_ERR_NOMEM, rc);
  rc = cfc_mock_alloc_reset();
  ASSERT_EQ(CFC_OK, rc);

  /* Single-threaded mutex lifecycle */
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, NULL, &mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_lock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_unlock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(mtx == NULL);

  /* Custom allocator + free failure on mutex destroy */
  memset(&ctx, 0, sizeof(ctx));
  ctx.fail_free_at = 1;
  custom_alloc.ctx = &ctx;
  custom_alloc.malloc_fn = test_custom_malloc_cb;
  custom_alloc.realloc_fn = test_custom_realloc_cb;
  custom_alloc.free_fn = test_custom_free_cb;
  rc = cfc_mutex_create(CFC_SYNC_SINGLE_THREADED, &custom_alloc, &mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx);
  ASSERT_EQ(CFC_ERR_IO, rc);

  /* Mock mutex fault-injection validation */
  rc = cfc_mock_mutex_fail_set((cfc_mock_mutex_op_e)-1, 0);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mock_mutex_fail_set((cfc_mock_mutex_op_e)99, 0);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, -1);
  ASSERT_EQ(CFC_ERR_INVAL, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_NONE, -1);
  ASSERT_EQ(CFC_OK, rc);

#ifndef CFC_SINGLE_THREADED
  /* Multi-threaded init countdown (1 succeeds, 2nd fails) + cleanup free fail
   */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, NULL, &mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, NULL, &mtx2);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  memset(&ctx, 0, sizeof(ctx));
  ctx.fail_free_at = 1;
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, &custom_alloc, &mtx2);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  ASSERT_EQ(1, ctx.free_calls);

  /* Lock countdown (1 succeeds, 2nd fails) */
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_lock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_unlock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_lock(mtx);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  /* Unlock countdown (1 succeeds, 2nd fails) */
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_lock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_unlock(mtx);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_unlock(mtx);
  ASSERT_EQ(CFC_ERR_SYNC, rc);

  /* Free countdown (1 succeeds on mtx2, 2nd fails on mtx, then reset & destroy)
   */
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, NULL, &mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_FREE, 1);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx);
  ASSERT_EQ(CFC_ERR_SYNC, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx);
  ASSERT_EQ(CFC_OK, rc);
#else
  rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, NULL, &mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_lock(mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_unlock(mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mutex_destroy(&mtx2);
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_mock_mutex_fail_reset();
  ASSERT_EQ(CFC_OK, rc);
#endif

  /* UI Dispatcher tests */
  rc = cfc_ui_dispatch(NULL, NULL, NULL);
  ASSERT_EQ(CFC_ERR_INVAL, rc);

  memset(&dst, 0, sizeof(dst));
  dst.return_code = CFC_OK;
  rc = cfc_ui_dispatch(NULL, test_ui_task_cb, &dst);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(1, dst.run_count);

  disp.dispatch_fn = NULL;
  disp.ui_ctx = &dst;
  dst.return_code = CFC_ERR_CANCELLED;
  rc = cfc_ui_dispatch(&disp, test_ui_task_cb, &dst);
  ASSERT_EQ(CFC_ERR_CANCELLED, rc);
  ASSERT_EQ(2, dst.run_count);
  ASSERT_EQ(0, dst.wrapper_count);

  disp.dispatch_fn = test_ui_dispatcher_cb;
  dst.return_code = CFC_OK;
  rc = cfc_ui_dispatch(&disp, test_ui_task_cb, &dst);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(3, dst.run_count);
  ASSERT_EQ(1, dst.wrapper_count);
  PASS();
}

/** @brief Row descriptor for strict-C89 RUN_TABLE error-string matrix. */
typedef struct test_err_table_row {
  /** @brief Case suffix appended by RUN_TABLE. */
  const char *name;
  /** @brief Enumerated error code under test. */
  cfc_error_e code;
  /** @brief Substring expected inside cfc_error_string output. */
  const char *expected_substr;
} test_err_table_row_t;

/** @brief Helper assertion sub-function exercised via CHECK_CALL. */
TEST assert_error_row_valid_helper(const test_err_table_row_t *row) {
  const char *msg = NULL;
  cfc_error_e rc = CFC_OK;

  ASSERT_NOT_NULL(row);
  rc = cfc_error_string(row->code, &msg);
  ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
  ASSERT_NOT_NULL(msg);
  EXPECT_STR_CONTAINS(msg, row->expected_substr);
  PASS();
}

/** @brief Parametric table row test invoked by RUN_TABLE. */
TEST test_error_string_table_row(const test_err_table_row_t *row) {
  ASSERT_NOT_NULL(row);
  SCOPED_TRACE_BEGIN(row->name);
  CHECK_CALL(assert_error_row_valid_helper(row));
  SCOPED_TRACE_END();
  PASS();
}

/**
 * @brief Exhaustive greatest.h tracked OOM sweep target covering cfc_allocator,
 * cfc_arena, cfc_strdup/strndup, and cfc_mutex unwind paths with zero leaks.
 * @param udata Optional context label pointer (unused when NULL).
 * @return GREATEST_ERR_SUCCESS or GREATEST_ERR_OUT_OF_MEMORY.
 */
static NO_DISCARD greatest_err_t
sweep_foundation_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_arena_t *arena = NULL;
  cfc_arena_savepoint_t sp;
  cfc_mutex_t *mtx = NULL;
  void *blk = NULL;
  void *arr = NULL;
  char *dup1 = NULL;
  char *dup2 = NULL;
  const char *seed = udata != NULL ? (const char *)udata : "greatest-oom";
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  rc = cfc_alloc_calloc(&alloc, 4u, sizeof(int), &arr);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }
  rc = cfc_alloc_realloc(&alloc, arr, 8u * sizeof(int), &arr);
  if (rc != CFC_OK) {
    cr = cfc_alloc_free(&alloc, &arr);
    return cfc_greatest_oom_rc(cr != CFC_OK ? cr : rc);
  }

  rc = cfc_strdup(&alloc, seed, &dup1);
  if (rc != CFC_OK) {
    cr = cfc_alloc_free(&alloc, &arr);
    return cfc_greatest_oom_rc(cr != CFC_OK ? cr : rc);
  }
  rc = cfc_strndup(&alloc, dup1, 8u, &dup2);
  if (rc != CFC_OK) {
    cr = cfc_alloc_free(&alloc, (void **)&dup1);
    rc = cr != CFC_OK ? cr : rc;
    cr = cfc_alloc_free(&alloc, &arr);
    return cfc_greatest_oom_rc(cr != CFC_OK ? cr : rc);
  }

  rc = cfc_arena_create(&alloc, 64u, &arena);
  if (rc != CFC_OK) {
    cr = cfc_alloc_free(&alloc, (void **)&dup2);
    rc = cr != CFC_OK ? cr : rc;
    cr = cfc_alloc_free(&alloc, (void **)&dup1);
    rc = cr != CFC_OK ? cr : rc;
    cr = cfc_alloc_free(&alloc, &arr);
    return cfc_greatest_oom_rc(cr != CFC_OK ? cr : rc);
  }

  rc = cfc_arena_save(arena, &sp);
  if (rc == CFC_OK) {
    rc = cfc_arena_alloc(arena, 48u, 8u, &blk);
  }
  if (rc == CFC_OK) {
    rc = cfc_arena_alloc(arena, 96u, 8u, &blk);
  }
  if (rc == CFC_OK) {
    rc = cfc_arena_restore(arena, sp);
  }
  if (rc == CFC_OK) {
    rc = cfc_mutex_create(CFC_SYNC_MULTI_THREADED, &alloc, &mtx);
  }
  if (rc == CFC_OK) {
    rc = cfc_mutex_lock(mtx);
    if (rc == CFC_OK) {
      rc = cfc_mutex_unlock(mtx);
    }
  }

  cr = cfc_mutex_destroy(&mtx);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_arena_destroy(&arena);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, (void **)&dup2);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, (void **)&dup1);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, &arr);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/**
 * @brief Exercises greatest.h OOM budgets, max-single ceilings, periodic
 * faults, zero/max allocation assertions, LIFO DEFER cleanup, and single-shot
 * sweeps.
 */
TEST test_greatest_oom_budgets_and_defer(void) {
  static char label[] = "foundation-single-shot";
  void *p1 = NULL;
  void *p2 = NULL;
  const char *ver = NULL;
  cfc_error_e rc = CFC_OK;

  /* 1. Single-shot OOM sweep complement to SUITE's sticky RUN_OOM_TEST */
  ASSERT_OOM_SWEEP(sweep_foundation_greatest_oom_target, label, 0);

  /* 2. Install tracked default allocator with LIFO DEFER restoration */
  OOM_RESET();
  TRY(cfc_greatest_oom_install_default());
  DEFER(cfc_greatest_oom_uninstall_defer_cb, NULL);

  ASSERT_ZERO_ALLOCS(rc = cfc_error_string(CFC_OK, &ver));
  ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
  ASSERT_NOT_NULL(ver);

  /* 3. Max single-allocation ceiling */
  OOM_SET_MAX_SINGLE(64u);
  rc = cfc_malloc(128u, &p1);
  EXPECT_ENUM_EQ(CFC_ERR_NOMEM, rc, cfc_greatest_error_str);
  ASSERT_NULL(p1);
  ASSERT_MAX_ALLOCS(2UL, rc = cfc_malloc(32u, &p1));
  ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_free(&p1), cfc_greatest_error_str);
  OOM_SET_MAX_SINGLE(0u);
  ASSERT_NO_LEAKS();

  /* 4. Live heap byte budget ceiling & peak-bytes assertion */
  OOM_RESET();
  OOM_SET_BUDGET(96u);
  ASSERT_MAX_PEAK_BYTES(96u, {
    rc = cfc_malloc(64u, &p1);
    ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
    rc = cfc_malloc(64u, &p2);
    EXPECT_ENUM_EQ(CFC_ERR_NOMEM, rc, cfc_greatest_error_str);
    ASSERT_NULL(p2);
    rc = cfc_free(&p1);
    ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
  });
  ASSERT_NO_LEAKS();

  /* 5. Periodic OOM fault cadence (every 2nd allocation fails) */
  OOM_RESET();
  OOM_FAIL_EVERY(2UL);
  rc = cfc_malloc(24u, &p1);
  ASSERT_ENUM_EQ(CFC_OK, rc, cfc_greatest_error_str);
  rc = cfc_malloc(24u, &p2);
  EXPECT_ENUM_EQ(CFC_ERR_NOMEM, rc, cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_free(&p1), cfc_greatest_error_str);
  OOM_FAIL_EVERY(0UL);
  ASSERT_NO_LEAKS();
  PASS();
}

/** @brief Foundation test suite definition. */
SUITE(foundation_suite) {
  static const test_err_table_row_t err_rows[4] = {
      {"ok", CFC_OK, "Success"},
      {"nomem", CFC_ERR_NOMEM, "memory"},
      {"inval", CFC_ERR_INVAL, "Invalid"},
      {"overflow", CFC_ERR_OVERFLOW, "overflow"}};

  RUN_TEST(test_error_strings_and_version);
  RUN_TEST(test_upstream_error_translators);
  RUN_TEST(test_memory_allocator_and_oom);
  RUN_TEST(test_arena_lifecycle_and_branches);
  RUN_TEST(test_safe_strings);
  RUN_TEST(test_sync_and_dispatcher);
  RUN_OOM_TEST(sweep_foundation_greatest_oom_target, NULL, 1);
  RUN_TEST(test_greatest_oom_budgets_and_defer);
  RUN_TABLE(err_rows, 4u, name, test_error_string_table_row);
}

/**
 * @brief Standalone test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 if all tests pass, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(foundation_suite);
  GREATEST_MAIN_END();
}
