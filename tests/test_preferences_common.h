/**
 * @file test_preferences_common.h
 * @brief Shared fixtures and fault-injection hooks for `test_preferences.c` and
 * `test_preferences_faults.c`.
 */

#ifndef CFC_TEST_PREFERENCES_COMMON_H
#define CFC_TEST_PREFERENCES_COMMON_H

/* clang-format off */
#include <stddef.h>
#ifndef CFC_NO_ROOM
#ifndef C_ORM_TEST_ALLOCATOR
#define C_ORM_TEST_ALLOCATOR 1
#endif
#include "c_orm_meta.h"
#endif
#include "cfc/cfc.h"
#include "greatest.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifdef CFC_TESTING
/**
 * @brief Custom `cdd-c` JSON malloc hook routing through `cfc_malloc` for OOM
 * sweeps.
 * @param sz Requested allocation size in bytes.
 * @return Allocated pointer or NULL on simulated OOM.
 */
void *cdd_pref_hook_malloc(size_t sz);

/**
 * @brief Custom `cdd-c` JSON free hook routing through `cfc_free`.
 * @param p Pointer to release.
 */
void cdd_pref_hook_free(void *p);
#endif

/**
 * @brief Removes a temporary test file if it exists (ignoring absence).
 * @param utf8_path Temporary file path to clean up.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cleanup_tmp_file_destroy(const char *utf8_path);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_PREFERENCES_COMMON_H */
