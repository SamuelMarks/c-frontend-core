/**
 * @file types.h
 * @brief Portable C89 fixed-width types, booleans, format specifiers, and
 * opaque handle forward declarations.
 */

#ifndef CFC_TYPES_H
#define CFC_TYPES_H

/* clang-format off */
#include <stddef.h>
#if defined(_MSC_VER) && (_MSC_VER < 1600)
#else
#include <stdint.h>
#endif
#include "cfc/export.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#if defined(_MSC_VER) && (_MSC_VER < 1600)
/** @brief Signed 8-bit integer for legacy MSVC (< VS 2010). */
typedef signed __int8 int8_t;
/** @brief Signed 16-bit integer for legacy MSVC (< VS 2010). */
typedef signed __int16 int16_t;
/** @brief Signed 32-bit integer for legacy MSVC (< VS 2010). */
typedef signed __int32 int32_t;
/** @brief Signed 64-bit integer for legacy MSVC (< VS 2010). */
typedef signed __int64 int64_t;
/** @brief Unsigned 8-bit integer for legacy MSVC (< VS 2010). */
typedef unsigned __int8 uint8_t;
/** @brief Unsigned 16-bit integer for legacy MSVC (< VS 2010). */
typedef unsigned __int16 uint16_t;
/** @brief Unsigned 32-bit integer for legacy MSVC (< VS 2010). */
typedef unsigned __int32 uint32_t;
/** @brief Unsigned 64-bit integer for legacy MSVC (< VS 2010). */
typedef unsigned __int64 uint64_t;
#endif

/**
 * @brief Strongly-typed C89 boolean enumeration.
 */
typedef enum cfc_bool {
  /** @brief Logical false value (0). */
  CFC_FALSE = 0,
  /** @brief Logical true value (1). */
  CFC_TRUE = 1
} cfc_bool_e;

/** @brief Portable printf format specifier for int32_t (cast via
 * CFC_CAST_INT32). */
#define CFC_INT32_FMT "%ld"
/**
 * @brief Casts an int32_t value to match CFC_INT32_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT32(x) ((long)(x))

/** @brief Portable printf format specifier for uint32_t (cast via
 * CFC_CAST_UINT32). */
#define CFC_UINT32_FMT "%lu"
/**
 * @brief Casts a uint32_t value to match CFC_UINT32_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT32(x) ((unsigned long)(x))

#if defined(_MSC_VER) ||                                                       \
    (defined(_WIN32) && !defined(_UCRT) &&                                     \
     (!defined(__USE_MINGW_ANSI_STDIO) || !__USE_MINGW_ANSI_STDIO))
/** @brief Portable printf format specifier for 64-bit signed integers. */
#define CFC_INT64_FMT "%I64d"
/** @brief Portable printf format specifier for 64-bit unsigned integers. */
#define CFC_UINT64_FMT "%I64u"
#if defined(__GNUC__) || defined(__clang__)
/**
 * @brief Casts an int64_t value to match CFC_INT64_FMT on MSVCRT MinGW.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) (__extension__(__int64)(x))
/**
 * @brief Casts a uint64_t value to match CFC_UINT64_FMT on MSVCRT MinGW.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) (__extension__(unsigned __int64)(x))
#else
/**
 * @brief Casts an int64_t value to match CFC_INT64_FMT on MSVC/Win32.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) ((__int64)(x))
/**
 * @brief Casts a uint64_t value to match CFC_UINT64_FMT on MSVC/Win32.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) ((unsigned __int64)(x))
#endif
#if defined(_MSC_VER)
/** @brief Portable printf format specifier for size_t. */
#define CFC_SIZE_FMT "%I64u"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT on MSVC.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) ((unsigned __int64)(x))
#elif defined(_WIN64)
/** @brief Portable printf format specifier for size_t on Win64 MSVCRT. */
#define CFC_SIZE_FMT "%I64u"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT on Win64 MSVCRT.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) (__extension__(unsigned __int64)(x))
#else
/** @brief Portable printf format specifier for size_t on 32-bit Win32. */
#define CFC_SIZE_FMT "%lu"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT on 32-bit Win32.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) ((unsigned long)(x))
#endif
#elif defined(__LP64__) || defined(_LP64)
/** @brief Portable printf format specifier for 64-bit signed integers on LP64.
 */
#define CFC_INT64_FMT "%ld"
/**
 * @brief Casts an int64_t value to match CFC_INT64_FMT on LP64.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) ((long)(x))
/** @brief Portable printf format specifier for 64-bit unsigned integers on
 * LP64. */
#define CFC_UINT64_FMT "%lu"
/**
 * @brief Casts a uint64_t value to match CFC_UINT64_FMT on LP64.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) ((unsigned long)(x))
/** @brief Portable printf format specifier for size_t on LP64. */
#define CFC_SIZE_FMT "%lu"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT on LP64.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) ((unsigned long)(x))
#elif (defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 199901L)) ||          \
    defined(__MINGW32__) || defined(__MINGW64__) || defined(__GNUC__) ||       \
    defined(__clang__)
/** @brief Portable printf format specifier for 64-bit signed integers. */
#define CFC_INT64_FMT "%lld"
/** @brief Portable printf format specifier for 64-bit unsigned integers. */
#define CFC_UINT64_FMT "%llu"
#if defined(__GNUC__) || defined(__clang__)
/**
 * @brief Casts an int64_t value to match CFC_INT64_FMT in C89 GNU/Clang mode.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) (__extension__(long long)(x))
/**
 * @brief Casts a uint64_t value to match CFC_UINT64_FMT in C89 GNU/Clang mode.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) (__extension__(unsigned long long)(x))
#else
/**
 * @brief Casts an int64_t value to match CFC_INT64_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) ((long long)(x))
/**
 * @brief Casts a uint64_t value to match CFC_UINT64_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) ((unsigned long long)(x))
#endif
#if defined(_WIN64)
/** @brief Portable printf format specifier for size_t on LLP64 Win64. */
#define CFC_SIZE_FMT "%llu"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT on LLP64 Win64.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) (__extension__(unsigned long long)(x))
#else
/** @brief Portable printf format specifier for size_t. */
#define CFC_SIZE_FMT "%lu"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) ((unsigned long)(x))
#endif
#else
/** @brief Strict C89 fallback printf format specifier for signed integers. */
#define CFC_INT64_FMT "%ld"
/**
 * @brief Casts an integer value to match CFC_INT64_FMT in strict C89 32-bit
 * mode.
 * @param x Expression to cast.
 */
#define CFC_CAST_INT64(x) ((long)(x))
/** @brief Strict C89 fallback printf format specifier for unsigned integers. */
#define CFC_UINT64_FMT "%lu"
/**
 * @brief Casts an unsigned value to match CFC_UINT64_FMT in strict C89 32-bit
 * mode.
 * @param x Expression to cast.
 */
#define CFC_CAST_UINT64(x) ((unsigned long)(x))
/** @brief Strict C89 fallback printf format specifier for size_t. */
#define CFC_SIZE_FMT "%lu"
/**
 * @brief Casts a size_t value to match CFC_SIZE_FMT.
 * @param x Expression to cast.
 */
#define CFC_CAST_SIZE(x) ((unsigned long)(x))
#endif

/** @brief Opaque hierarchical bump arena allocator handle. */
typedef struct cfc_arena cfc_arena_t;

/** @brief Opaque cross-platform mutex synchronization handle. */
typedef struct cfc_mutex cfc_mutex_t;

/** @brief Opaque reactive dependency graph context handle. */
typedef struct cfc_signal_graph cfc_signal_graph_t;

/** @brief Opaque writable reactive signal handle. */
typedef struct cfc_signal cfc_signal_t;

/** @brief Opaque derived computed signal handle. */
typedef struct cfc_computed cfc_computed_t;

/** @brief Opaque reactive side-effect handle. */
typedef struct cfc_effect cfc_effect_t;

/** @brief Opaque application state registry handle. */
typedef struct cfc_state_registry cfc_state_registry_t;

/** @brief Opaque view-agnostic navigation router handle. */
typedef struct cfc_router cfc_router_t;

/** @brief Opaque parsed route match request handle. */
typedef struct cfc_route_request cfc_route_request_t;

/** @brief Opaque predictive back gesture state machine handle. */
typedef struct cfc_predictive_back cfc_predictive_back_t;

/** @brief Opaque Room-inspired database lifecycle handle. */
typedef struct cfc_room_db cfc_room_db_t;

/** @brief Opaque metadata-driven Room Data Access Object handle. */
typedef struct cfc_room_dao cfc_room_dao_t;

/** @brief Opaque Room table invalidation tracker handle. */
typedef struct cfc_room_invalidation cfc_room_invalidation_t;

/** @brief Opaque Room offline-first synchronization engine handle. */
typedef struct cfc_room_sync cfc_room_sync_t;

/** @brief Opaque paginated, sorted, and filtered reactive data source handle.
 */
typedef struct cfc_data_source cfc_data_source_t;

/** @brief Opaque Room DAO paging data-source bridge handle. */
typedef struct cfc_room_paging cfc_room_paging_t;

/** @brief Opaque reactive single-field form control handle. */
typedef struct cfc_form_control cfc_form_control_t;

/** @brief Opaque hierarchical keyed form group handle. */
typedef struct cfc_form_group cfc_form_group_t;

/** @brief Opaque dynamic indexed form array handle. */
typedef struct cfc_form_array cfc_form_array_t;

/** @brief Opaque multi-step validated form wizard handle. */
typedef struct cfc_wizard cfc_wizard_t;

/** @brief Opaque cross-platform key-value preferences and secret store handle.
 */
typedef struct cfc_preferences cfc_preferences_t;

/** @brief Opaque headless internationalization and localization catalog handle.
 */
typedef struct cfc_i18n cfc_i18n_t;

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TYPES_H */
