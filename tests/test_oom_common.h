/**
 * @file test_oom_common.h
 * @brief Shared greatest.h tracked OOM allocator bridges, enum string
 * formatter, and LIFO DEFER cleanup callbacks for c-frontend-core tests.
 */

#ifndef CFC_TEST_OOM_COMMON_H
#define CFC_TEST_OOM_COMMON_H

/* clang-format off */
#include <stddef.h>
#include "greatest.h"
#include "cfc/error.h"
#include "cfc/memory.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Formats a cfc_error_e integer value for ASSERT_ENUM_EQ /
 * EXPECT_ENUM_EQ.
 * @param value Integer representation of cfc_error_e.
 * @param out_str Non-NULL output pointer receiving NUL-terminated enum name.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_NULL_ARG if out_str
 * is NULL.
 */
NO_DISCARD greatest_err_t cfc_greatest_error_str(int value,
                                                 const char **out_str);

/**
 * @brief Maps a cfc_error_e outcome from an OOM sweep workload to
 * greatest_err_t.
 * @param rc Return code from the cfc workload under test.
 * @return GREATEST_ERR_SUCCESS for CFC_OK, GREATEST_ERR_OUT_OF_MEMORY for
 * CFC_ERR_NOMEM, or GREATEST_ERR_FAILURE for unexpected error codes.
 */
NO_DISCARD greatest_err_t cfc_greatest_oom_rc(cfc_error_e rc);

/**
 * @brief Initializes a cfc_allocator_t vtable backed by greatest's tracked OOM
 * allocator (Pattern A in greatest AGENTS.md).
 * @param out_alloc Non-NULL output allocator vtable to populate.
 * @return CFC_OK on success, or CFC_ERR_INVAL if out_alloc is NULL.
 */
CFC_NO_DISCARD cfc_error_e
cfc_greatest_oom_allocator_init(cfc_allocator_t *out_alloc);

/**
 * @brief Installs greatest's tracked OOM allocator as cfc's default allocator.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_oom_install_default(void);

/**
 * @brief Restores cfc's CRT default allocator after OOM testing.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_oom_uninstall_default(void);

/**
 * @brief LIFO DEFER callback restoring cfc's default allocator (or udata
 * allocator if non-NULL).
 * @param udata Optional cfc_allocator_t pointer to restore (NULL restores CRT).
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_oom_uninstall_defer_cb(void *udata);

#if !defined(CFC_NO_ROOM) || !defined(CFC_NO_PREFERENCES) ||                   \
    !defined(CFC_NO_I18N)
/**
 * @brief Macro-hooked malloc bridge routing cdd-c JSON allocations to
 * TRACK_ALLOC (Pattern B in greatest AGENTS.md).
 * @param sz Number of bytes requested.
 * @return Tracked heap pointer, or NULL on injected/OS OOM.
 */
void *cfc_greatest_cdd_oom_malloc(size_t sz);

/**
 * @brief Macro-hooked free bridge routing cdd-c JSON frees to TRACK_FREE
 * (Pattern B in greatest AGENTS.md).
 * @param p Pointer previously allocated by cfc_greatest_cdd_oom_malloc.
 */
void cfc_greatest_cdd_oom_free(void *p);

/**
 * @brief Installs greatest's tracked OOM hooks into cdd_json.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_install(void);

/**
 * @brief Restores cdd_json default CRT allocation functions.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_uninstall(void);

/**
 * @brief LIFO DEFER callback restoring cdd_json default allocation functions.
 * @param udata Optional unused context pointer (must be NULL).
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_uninstall_defer_cb(void *udata);
#endif

#if !defined(CFC_NO_ROOM) && defined(C_ORM_TEST_ALLOCATOR)
/**
 * @brief Installs greatest's tracked OOM allocator hooks into c-orm.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_orm_oom_install(void);

/**
 * @brief Restores c-orm default CRT allocation functions.
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_orm_oom_uninstall(void);

/**
 * @brief LIFO DEFER callback restoring c-orm default allocation functions.
 * @param udata Optional unused context pointer (must be NULL).
 * @return GREATEST_ERR_SUCCESS on success, or GREATEST_ERR_FAILURE on error.
 */
NO_DISCARD greatest_err_t cfc_greatest_orm_oom_uninstall_defer_cb(void *udata);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_OOM_COMMON_H */
