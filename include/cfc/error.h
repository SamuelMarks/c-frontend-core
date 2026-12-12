/**
 * @file error.h
 * @brief Unified error enumeration, nodiscard annotations, and upstream error
 * translators for c-frontend-core.
 */

#ifndef CFC_ERROR_H
#define CFC_ERROR_H

/* clang-format off */
#if defined(_MSC_VER) && (_MSC_VER >= 1700)
#include <sal.h>
#endif
#include "cfc/export.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#if defined(__DOXYGEN__)
/** @brief Marks a function so discarding its return value emits a warning. */
#define CFC_NO_DISCARD
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR
#elif defined(__cplusplus) && (__cplusplus >= 201703L)
/** @brief Marks a function so discarding its return value emits a warning. */
#define CFC_NO_DISCARD [[nodiscard]]
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR
#elif defined(_MSVC_LANG) && (_MSVC_LANG >= 201703L)
/** @brief Marks a function so discarding its return value emits a warning. */
#define CFC_NO_DISCARD [[nodiscard]]
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR
#elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 202311L)
/** @brief Marks a function so discarding its return value emits a warning. */
#define CFC_NO_DISCARD [[nodiscard]]
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR
#elif defined(__GNUC__) || defined(__clang__)
/** @brief Marks a function so discarding its return value emits a warning. */
#define CFC_NO_DISCARD __attribute__((warn_unused_result))
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR __attribute__((warn_unused_result))
#elif defined(_MSC_VER) && (_MSC_VER >= 1700)
/** @brief Marks a function so discarding its return value emits a SAL warning.
 */
#define CFC_NO_DISCARD _Check_return_
/** @brief Marks a function-pointer typedef so discarding its return warns. */
#define CFC_NO_DISCARD_FN_PTR _Check_return_
#else
/** @brief Fallback nodiscard annotation for legacy C89 compilers. */
#define CFC_NO_DISCARD
/** @brief Fallback function-pointer nodiscard annotation. */
#define CFC_NO_DISCARD_FN_PTR
#endif

/**
 * @brief Single unified error status enumeration returned and percolated by all
 * c-frontend-core functions.
 */
typedef enum cfc_error {
  /** @brief Operation completed successfully. */
  CFC_OK = 0,
  /** @brief Dynamic memory or arena allocation failed. */
  CFC_ERR_NOMEM = 1,
  /** @brief Invalid or NULL argument supplied. */
  CFC_ERR_INVAL = 2,
  /** @brief Requested entity, route, key, or resource was not found. */
  CFC_ERR_NOT_FOUND = 3,
  /** @brief Filesystem or stream input/output failure. */
  CFC_ERR_IO = 4,
  /** @brief Database driver, SQL, or transaction failure. */
  CFC_ERR_DB = 5,
  /** @brief Network transport, connection, or timeout failure. */
  CFC_ERR_NETWORK = 6,
  /** @brief Remote server returned an unexpected HTTP error status code. */
  CFC_ERR_HTTP_STATUS = 7,
  /** @brief Authentication or authorization failure (e.g., HTTP 401/403). */
  CFC_ERR_AUTH = 8,
  /** @brief Optimistic concurrency or remote sync conflict (e.g., HTTP
     409/412). */
  CFC_ERR_CONFLICT = 9,
  /** @brief Form or entity schema validation constraint failed. */
  CFC_ERR_VALIDATION = 10,
  /** @brief Malformed URI, JSON, catalog, or format syntax error. */
  CFC_ERR_PARSE = 11,
  /** @brief Arithmetic overflow or destination buffer capacity exceeded. */
  CFC_ERR_OVERFLOW = 12,
  /** @brief Navigation or savepoint stack is empty. */
  CFC_ERR_EMPTY_STACK = 13,
  /** @brief Cyclic dependency detected in reactive signal DAG. */
  CFC_ERR_CYCLE = 14,
  /** @brief Navigation blocked by a route activation/deactivation guard. */
  CFC_ERR_GUARD_BLOCKED = 15,
  /** @brief Maximum route guard redirect hop limit exceeded. */
  CFC_ERR_REDIRECT_LOOP = 16,
  /** @brief Asynchronous or cooperative operation was cancelled. */
  CFC_ERR_CANCELLED = 17,
  /** @brief Thread synchronization or UI dispatcher marshaling failure. */
  CFC_ERR_SYNC = 18,
  /** @brief Cryptographic encryption, decryption, or MAC verification failure.
   */
  CFC_ERR_CRYPTO = 19,
  /** @brief Requested operation or backend is unsupported in this
     configuration. */
  CFC_ERR_UNSUPPORTED = 20
} cfc_error_e;

/**
 * @brief Resolves a cfc_error_e enumerator to a human-readable static string.
 * @param err Error code to format.
 * @param out_str Non-NULL pointer receiving a static NUL-terminated string.
 * @return CFC_OK on success, or CFC_ERR_INVAL if out_str is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_error_string(cfc_error_e err,
                                                       const char **out_str);

/**
 * @brief Translates a c-orm error code (c_orm_error_t) to cfc_error_e.
 * @param orm_err Integer value of c_orm_error_t from c-orm.
 * @param out_err Non-NULL pointer receiving the mapped cfc_error_e.
 * @return CFC_OK on successful translation, or CFC_ERR_INVAL if out_err is
 * NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_error_from_orm(int orm_err,
                                                         cfc_error_e *out_err);

/**
 * @brief Translates a c-abstract-http error and HTTP status code to
 * cfc_error_e.
 * @param http_err Integer value of c_abstract_http_error_t.
 * @param status_code HTTP response status code (0 if no response received).
 * @param out_err Non-NULL pointer receiving the mapped cfc_error_e.
 * @return CFC_OK on successful translation, or CFC_ERR_INVAL if out_err is
 * NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_error_from_http(int http_err,
                                                          int status_code,
                                                          cfc_error_e *out_err);

/**
 * @brief Translates a c-fs error code (cfs_errc) to cfc_error_e.
 * @param cfs_err Integer value of cfs_errc from c-fs.
 * @param out_err Non-NULL pointer receiving the mapped cfc_error_e.
 * @return CFC_OK on successful translation, or CFC_ERR_INVAL if out_err is
 * NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_error_from_cfs(int cfs_err,
                                                         cfc_error_e *out_err);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ERROR_H */
