/**
 * @file signals.h
 * @brief Reactive Signals DAG, Computed Derived Signals, Side-Effects,
 * Transaction Batching, and Isolated Signal Graph Contexts.
 */

#ifndef CFC_SIGNALS_H
#define CFC_SIGNALS_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/sync.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Discriminator tag identifying the active member of
 * cfc_signal_payload_u.
 */
typedef enum cfc_signal_type {
  /** @brief Raw untyped pointer payload (ptr_val). */
  CFC_SIGNAL_TYPE_POINTER = 0,
  /** @brief Signed 32-bit integer payload (i32_val). */
  CFC_SIGNAL_TYPE_INT32 = 1,
  /** @brief Signed 64-bit integer payload (i64_val). */
  CFC_SIGNAL_TYPE_INT64 = 2,
  /** @brief IEEE-754 single-precision float payload (f32_val). */
  CFC_SIGNAL_TYPE_FLOAT32 = 3,
  /** @brief IEEE-754 double-precision float payload (f64_val). */
  CFC_SIGNAL_TYPE_FLOAT64 = 4,
  /** @brief Strongly-typed C89 boolean payload (bool_val). */
  CFC_SIGNAL_TYPE_BOOL = 5,
  /** @brief Deep-copied NUL-terminated heap string payload (str_val). */
  CFC_SIGNAL_TYPE_STRING = 6
} cfc_signal_type_e;

/**
 * @brief Strict C89 named union storing a reactive signal value without
 * anonymous union extensions (MSVC 2005 compatible).
 */
typedef union cfc_signal_payload {
  /** @brief Generic pointer value. */
  void *ptr_val;
  /** @brief Signed 32-bit integer value. */
  int32_t i32_val;
  /** @brief Signed 64-bit integer value. */
  int64_t i64_val;
  /** @brief 32-bit floating-point value. */
  float f32_val;
  /** @brief 64-bit floating-point value. */
  double f64_val;
  /** @brief Boolean enumerator value. */
  cfc_bool_e bool_val;
  /** @brief NUL-terminated string pointer (deep-copied for TYPE_STRING). */
  char *str_val;
} cfc_signal_payload_u;

/**
 * @brief Custom payload equality comparator callback signature.
 * @param a First signal payload value.
 * @param b Second signal payload value.
 * @param out_equal Non-NULL output pointer receiving CFC_TRUE or CFC_FALSE.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_equality_fn)(
    cfc_signal_payload_u a, cfc_signal_payload_u b, cfc_bool_e *out_equal);

/**
 * @brief Custom payload destructor callback invoked when a value is replaced or
 * its owning signal/computed node is destroyed.
 * @param val Signal payload value being released.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_destructor_fn)(cfc_signal_payload_u val);

/**
 * @brief Functional update callback transforming a signal's current value.
 * @param current_val Current payload value of the signal.
 * @param userdata Opaque user pointer supplied to cfc_signal_update.
 * @param out_new_val Non-NULL output pointer receiving the next payload value.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_signal_update_fn)(cfc_signal_payload_u current_val,
                                        void *userdata,
                                        cfc_signal_payload_u *out_new_val);

/**
 * @brief Generic computed derivation callback signature.
 * @param userdata Opaque user context supplied at computed creation.
 * @param out_val Non-NULL output pointer receiving computed payload.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_compute_fn)(void *userdata,
                                  cfc_signal_payload_u *out_val);

/**
 * @brief Typed int32_t computed derivation callback signature.
 * @param userdata Opaque user context supplied at computed creation.
 * @param out_val Non-NULL output pointer receiving computed int32_t value.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_compute_int32_fn)(void *userdata, int32_t *out_val);

/**
 * @brief Typed string computed derivation callback signature.
 * @param userdata Opaque user context supplied at computed creation.
 * @param out_val Non-NULL output pointer receiving a borrowed NUL-terminated
 * string (deep-copied into the computed node's owned storage).
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_compute_string_fn)(void *userdata, const char **out_val);

/**
 * @brief Typed boolean computed derivation callback signature.
 * @param userdata Opaque user context supplied at computed creation.
 * @param out_val Non-NULL output pointer receiving computed cfc_bool_e value.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_compute_bool_fn)(void *userdata, cfc_bool_e *out_val);

/**
 * @brief Reactive side-effect callback signature.
 * @param userdata Opaque user context supplied at effect creation.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_effect_fn)(void *userdata);

/**
 * @brief Optional cleanup disposer callback run before an effect re-executes or
 * when the effect is destroyed.
 * @param userdata Opaque user context supplied at effect creation.
 * @return CFC_OK on success, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_effect_cleanup_fn)(void *userdata);

/**
 * @brief Optional configuration parameters for signal, computed, and effect
 * creation.
 */
typedef struct cfc_signal_options {
  /** @brief Custom allocator for node storage (NULL uses graph's allocator). */
  const cfc_allocator_t *alloc;
  /** @brief Synchronization mode (used when creating lazy default graph). */
  cfc_sync_mode_e sync_mode;
  /** @brief Optional custom equality comparator (NULL uses type default). */
  cfc_equality_fn equality_fn;
  /** @brief Optional custom payload destructor (NULL uses type default). */
  cfc_destructor_fn destructor_fn;
} cfc_signal_options_t;

/* ========================================================================== */
/* Signal Graph Contexts, Batching & Untracked Scopes                         */
/* ========================================================================== */

/**
 * @brief Creates an isolated reactive dependency graph context.
 * @param alloc Optional custom allocator (NULL uses default allocator).
 * @param sync_mode Single-threaded or multi-threaded synchronization mode.
 * @param out_graph Non-NULL output pointer receiving the created graph handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_graph_create(const cfc_allocator_t *alloc, cfc_sync_mode_e sync_mode,
                        cfc_signal_graph_t **out_graph);

/**
 * @brief Destroys an isolated signal graph (must have 0 remaining live nodes).
 * @param graph Non-NULL address of graph handle pointer (*graph may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL if graph is NULL, or
 * CFC_ERR_CONFLICT if live signals/computed/effects are still registered.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_graph_destroy(cfc_signal_graph_t **graph);

/**
 * @brief Obtains (lazily initializing if needed) the default global graph.
 * @param out_graph Non-NULL output pointer receiving the default graph handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_graph_get_default(cfc_signal_graph_t **out_graph);

/**
 * @brief Shuts down and frees the default global graph when empty.
 * @return CFC_OK on success, or CFC_ERR_CONFLICT if live nodes still exist.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_graph_shutdown_default(void);

/**
 * @brief Begins a coalesced mutation batch on graph (NULL = default graph).
 * @param graph Optional target graph handle (NULL uses default global graph).
 * @return CFC_OK on success, or error code if default graph init/lock fails.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_batch_begin(cfc_signal_graph_t *graph);

/**
 * @brief Ends a mutation batch, flushing topological propagation at depth 0.
 * @param graph Optional target graph handle (NULL uses default global graph).
 * @return CFC_OK on success, CFC_ERR_EMPTY_STACK if no batch is active, or
 * percolated propagation/cycle error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_batch_end(cfc_signal_graph_t *graph);

/**
 * @brief Enters an untracked read scope suppressing dependency registration.
 * @param graph Optional target graph handle (NULL uses default global graph).
 * @return CFC_OK on success, or error code if default graph init/lock fails.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_untracked_begin(cfc_signal_graph_t *graph);

/**
 * @brief Exits an untracked read scope previously opened on graph.
 * @param graph Optional target graph handle (NULL uses default global graph).
 * @return CFC_OK on success, or CFC_ERR_EMPTY_STACK if not inside untracked.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_untracked_end(cfc_signal_graph_t *graph);

/* ========================================================================== */
/* Writable Signals                                                           */
/* ========================================================================== */

/**
 * @brief Creates a writable signal inside the default global graph.
 * @param initial_val Initial payload value (deep-copied if TYPE_STRING).
 * @param type Payload type discriminator.
 * @param opts Optional configuration options (may be NULL).
 * @param out_sig Non-NULL output pointer receiving the created signal handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_create(cfc_signal_payload_u initial_val, cfc_signal_type_e type,
                  const cfc_signal_options_t *opts, cfc_signal_t **out_sig);

/**
 * @brief Creates a writable signal inside a specific signal graph (or default).
 * @param graph Target graph handle (NULL uses default global graph).
 * @param initial_val Initial payload value (deep-copied if TYPE_STRING).
 * @param type Payload type discriminator.
 * @param opts Optional configuration options (may be NULL).
 * @param out_sig Non-NULL output pointer receiving the created signal handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_create_in_graph(
    cfc_signal_graph_t *graph, cfc_signal_payload_u initial_val,
    cfc_signal_type_e type, const cfc_signal_options_t *opts,
    cfc_signal_t **out_sig);

/**
 * @brief Reads a signal's current payload and tracks dependency if evaluating.
 * @param sig Non-NULL signal handle.
 * @param out_val Non-NULL output pointer receiving current payload value.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_get(cfc_signal_t *sig, cfc_signal_payload_u *out_val);

/**
 * @brief Reads a signal's current payload without registering a dependency
 * edge.
 * @param sig Non-NULL signal handle.
 * @param out_val Non-NULL output pointer receiving current payload value.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_peek(cfc_signal_t *sig, cfc_signal_payload_u *out_val);

/**
 * @brief Queries the payload type tag of a writable signal.
 * @param sig Non-NULL signal handle.
 * @param out_type Non-NULL output pointer receiving the signal's type tag.
 * @return CFC_OK on success, or CFC_ERR_INVAL if sig or out_type is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_get_type(const cfc_signal_t *sig, cfc_signal_type_e *out_type);

/**
 * @brief Updates a signal's value and propagates changes if unequal to
 * previous.
 * @param sig Non-NULL signal handle.
 * @param new_val New payload value (deep-copied if TYPE_STRING).
 * @return CFC_OK on success, CFC_ERR_CYCLE on DAG cycle, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_set(cfc_signal_t *sig, cfc_signal_payload_u new_val);

/**
 * @brief Applies update_fn to a signal's current value and sets the new value.
 * @param sig Non-NULL signal handle.
 * @param update_fn Non-NULL functional transformer callback.
 * @param userdata Opaque user pointer forwarded to update_fn.
 * @return CFC_OK on success, CFC_ERR_INVAL, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_update(
    cfc_signal_t *sig, cfc_signal_update_fn update_fn, void *userdata);

/**
 * @brief Destroys a writable signal, runs its payload destructor, and clears
 * *sig = NULL.
 * @param sig Non-NULL address of a signal handle pointer (*sig may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL, or percolated destructor/sync
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_destroy(cfc_signal_t **sig);

/* --- Ergonomic Typed Signal Helpers --- */

/**
 * @brief Creates a signed 32-bit integer signal in the default graph.
 * @param initial_val Initial int32_t value.
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_int32_create(int32_t initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads a signed 32-bit integer signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_INT32.
 * @param out_val Non-NULL output pointer receiving the int32_t value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_int32_get(cfc_signal_t *sig,
                                                           int32_t *out_val);

/**
 * @brief Sets a signed 32-bit integer signal value.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_INT32.
 * @param new_val New int32_t value.
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_int32_set(cfc_signal_t *sig,
                                                           int32_t new_val);

/**
 * @brief Creates a signed 64-bit integer signal in the default graph.
 * @param initial_val Initial int64_t value.
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_int64_create(int64_t initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads a signed 64-bit integer signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_INT64.
 * @param out_val Non-NULL output pointer receiving the int64_t value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_int64_get(cfc_signal_t *sig,
                                                           int64_t *out_val);

/**
 * @brief Sets a signed 64-bit integer signal value.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_INT64.
 * @param new_val New int64_t value.
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_int64_set(cfc_signal_t *sig,
                                                           int64_t new_val);

/**
 * @brief Creates a 64-bit double-precision float signal in the default graph.
 * @param initial_val Initial double value.
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_float64_create(double initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads a 64-bit double-precision float signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_FLOAT64.
 * @param out_val Non-NULL output pointer receiving the double value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_float64_get(cfc_signal_t *sig,
                                                             double *out_val);

/**
 * @brief Sets a 64-bit double-precision float signal value.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_FLOAT64.
 * @param new_val New double value.
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_float64_set(cfc_signal_t *sig,
                                                             double new_val);

/**
 * @brief Creates a boolean signal in the default graph.
 * @param initial_val Initial cfc_bool_e value.
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_bool_create(cfc_bool_e initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads a boolean signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_BOOL.
 * @param out_val Non-NULL output pointer receiving the cfc_bool_e value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_bool_get(cfc_signal_t *sig,
                                                          cfc_bool_e *out_val);

/**
 * @brief Sets a boolean signal value.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_BOOL.
 * @param new_val New cfc_bool_e value.
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_bool_set(cfc_signal_t *sig,
                                                          cfc_bool_e new_val);

/**
 * @brief Creates a deep-copied owned string signal in the default graph.
 * @param initial_val Initial NUL-terminated string (or NULL).
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_string_create(const char *initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads an owned string signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_STRING.
 * @param out_val Non-NULL output pointer receiving borrowed const char * view.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_string_get(cfc_signal_t *sig, const char **out_val);

/**
 * @brief Deep-copies new_val into an owned string signal and propagates
 * updates.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_STRING.
 * @param new_val New NUL-terminated string (or NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_string_set(cfc_signal_t *sig, const char *new_val);

/**
 * @brief Creates a generic pointer signal in the default graph.
 * @param initial_val Initial void * pointer value.
 * @param out_sig Non-NULL output pointer receiving the created signal.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_ptr_create(void *initial_val, cfc_signal_t **out_sig);

/**
 * @brief Reads a generic pointer signal (tracking dependencies).
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_POINTER.
 * @param out_val Non-NULL output pointer receiving the void * value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_ptr_get(cfc_signal_t *sig,
                                                         void **out_val);

/**
 * @brief Sets a generic pointer signal value.
 * @param sig Non-NULL signal handle of type CFC_SIGNAL_TYPE_POINTER.
 * @param new_val New void * value.
 * @return CFC_OK on success, CFC_ERR_INVAL on type mismatch, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_signal_ptr_set(cfc_signal_t *sig,
                                                         void *new_val);

/* ========================================================================== */
/* Computed Derived Signals                                                   */
/* ========================================================================== */

/**
 * @brief Creates a computed derived signal in the default global graph.
 * @param compute_fn Non-NULL derivation callback evaluated immediately and on
 * upstream changes.
 * @param userdata Opaque user pointer forwarded to compute_fn.
 * @param type Payload type discriminator.
 * @param opts Optional configuration options (may be NULL).
 * @param out_comp Non-NULL output pointer receiving created computed handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or evaluation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_computed_create(
    cfc_compute_fn compute_fn, void *userdata, cfc_signal_type_e type,
    const cfc_signal_options_t *opts, cfc_computed_t **out_comp);

/**
 * @brief Creates a computed derived signal in a specific graph (or default).
 * @param graph Target graph handle (NULL uses default global graph).
 * @param compute_fn Non-NULL derivation callback.
 * @param userdata Opaque user pointer forwarded to compute_fn.
 * @param type Payload type discriminator.
 * @param opts Optional configuration options (may be NULL).
 * @param out_comp Non-NULL output pointer receiving created computed handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or evaluation error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_computed_create_in_graph(
    cfc_signal_graph_t *graph, cfc_compute_fn compute_fn, void *userdata,
    cfc_signal_type_e type, const cfc_signal_options_t *opts,
    cfc_computed_t **out_comp);

/**
 * @brief Reads a computed signal's cached value and tracks dependency edge.
 * @param comp Non-NULL computed signal handle.
 * @param out_val Non-NULL output pointer receiving current derived payload.
 * @return CFC_OK on success, CFC_ERR_CYCLE on self-referential cycle, or error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_get(cfc_computed_t *comp, cfc_signal_payload_u *out_val);

/**
 * @brief Reads a computed signal's cached value without tracking dependencies.
 * @param comp Non-NULL computed signal handle.
 * @param out_val Non-NULL output pointer receiving current derived payload.
 * @return CFC_OK on success, CFC_ERR_CYCLE if currently evaluating, or error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_peek(cfc_computed_t *comp, cfc_signal_payload_u *out_val);

/**
 * @brief Creates a typed int32_t computed signal in the default graph.
 * @param compute_fn Non-NULL int32_t derivation callback.
 * @param userdata Opaque user pointer forwarded to compute_fn.
 * @param out_comp Non-NULL output pointer receiving created computed handle.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_computed_int32_create(
    cfc_compute_int32_fn compute_fn, void *userdata, cfc_computed_t **out_comp);

/**
 * @brief Reads a typed int32_t computed signal (tracking dependencies).
 * @param comp Non-NULL computed handle of type CFC_SIGNAL_TYPE_INT32.
 * @param out_val Non-NULL output pointer receiving derived int32_t value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_int32_get(cfc_computed_t *comp, int32_t *out_val);

/**
 * @brief Creates a typed string computed signal in the default graph.
 * @param compute_fn Non-NULL string derivation callback.
 * @param userdata Opaque user pointer forwarded to compute_fn.
 * @param out_comp Non-NULL output pointer receiving created computed handle.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_string_create(cfc_compute_string_fn compute_fn, void *userdata,
                           cfc_computed_t **out_comp);

/**
 * @brief Reads a typed string computed signal (tracking dependencies).
 * @param comp Non-NULL computed handle of type CFC_SIGNAL_TYPE_STRING.
 * @param out_val Non-NULL output pointer receiving borrowed const char * view.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_string_get(cfc_computed_t *comp, const char **out_val);

/**
 * @brief Creates a typed boolean computed signal in the default graph.
 * @param compute_fn Non-NULL boolean derivation callback.
 * @param userdata Opaque user pointer forwarded to compute_fn.
 * @param out_comp Non-NULL output pointer receiving created computed handle.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_computed_bool_create(
    cfc_compute_bool_fn compute_fn, void *userdata, cfc_computed_t **out_comp);

/**
 * @brief Reads a typed boolean computed signal (tracking dependencies).
 * @param comp Non-NULL computed handle of type CFC_SIGNAL_TYPE_BOOL.
 * @param out_val Non-NULL output pointer receiving derived cfc_bool_e value.
 * @return CFC_OK on success, or CFC_ERR_INVAL on NULL or type mismatch.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_bool_get(cfc_computed_t *comp, cfc_bool_e *out_val);

/**
 * @brief Destroys a computed signal, releases its cached payload, and sets
 * *comp = NULL.
 * @param comp Non-NULL address of computed handle pointer (*comp may be NULL).
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_computed_destroy(cfc_computed_t **comp);

/* ========================================================================== */
/* Reactive Side-Effects                                                      */
/* ========================================================================== */

/**
 * @brief Creates a reactive effect in the default global graph and runs it
 * once.
 * @param effect_fn Non-NULL effect callback executed immediately and whenever
 * tracked dependencies change.
 * @param on_cleanup_fn Optional cleanup disposer callback run prior to each
 * re-execution and on cfc_effect_destroy (may be NULL).
 * @param userdata Opaque user context forwarded to effect_fn and on_cleanup_fn.
 * @param dispatcher Optional UI thread dispatcher for marshaling executions
 * (may be NULL for inline synchronous execution).
 * @param opts Optional allocator/sync options (may be NULL).
 * @param out_effect Non-NULL output pointer receiving created effect handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or effect error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_effect_create(cfc_effect_fn effect_fn, cfc_effect_cleanup_fn on_cleanup_fn,
                  void *userdata, const cfc_ui_dispatcher_t *dispatcher,
                  const cfc_signal_options_t *opts, cfc_effect_t **out_effect);

/**
 * @brief Creates a reactive effect in a specific signal graph (or default).
 * @param graph Target graph handle (NULL uses default global graph).
 * @param effect_fn Non-NULL effect callback.
 * @param on_cleanup_fn Optional cleanup disposer callback (may be NULL).
 * @param userdata Opaque user context forwarded to callbacks.
 * @param dispatcher Optional UI thread dispatcher (may be NULL).
 * @param opts Optional allocator/sync options (may be NULL).
 * @param out_effect Non-NULL output pointer receiving created effect handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or effect error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_effect_create_in_graph(
    cfc_signal_graph_t *graph, cfc_effect_fn effect_fn,
    cfc_effect_cleanup_fn on_cleanup_fn, void *userdata,
    const cfc_ui_dispatcher_t *dispatcher, const cfc_signal_options_t *opts,
    cfc_effect_t **out_effect);

/**
 * @brief Destroys a reactive effect, invokes on_cleanup_fn if active, and sets
 * *effect = NULL.
 * @param effect Non-NULL address of effect handle pointer (*effect may be
 * NULL).
 * @return CFC_OK on success, or percolated cleanup/sync error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_effect_destroy(cfc_effect_t **effect);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_SIGNALS_H */
