# `c-frontend-core` (`cfc`) — Architecture & Internals Reference

This document details the internal architecture, data structures, invariants, algorithms, state machines, concurrency protocols, and modular decoupling strategies of `c-frontend-core` (`cfc`).

For build instructions and feature matrices, see **[README.md](README.md)**. For copy-pasteable strict C89 code recipes across every subsystem, see **[USAGE.md](USAGE.md)**.

---

## Table of Contents

1. [Core Architectural Philosophy & Strict C89 Invariants](#1-core-architectural-philosophy--strict-c89-invariants)
2. [Unified Error Domain, Total Percolation & AST Static Verification](#2-unified-error-domain-total-percolation--ast-static-verification)
3. [Layered Module Graph & Compile-Time Modular Decoupling](#3-layered-module-graph--compile-time-modular-decoupling)
4. [Foundation Layer Internals (`memory`, `arena`, `string_safe`, `sync`)](#4-foundation-layer-internals-memory-arena-string_safe-sync)
5. [Reactive Signals DAG & Glitch-Free Topological Engine (`signals`, `state_registry`)](#5-reactive-signals-dag--glitch-free-topological-engine-signals-state_registry)
6. [View-Agnostic Router, HTML5 History Bridge & Predictive Back (`router`, `predictive_back`)](#6-view-agnostic-router-html5-history-bridge--predictive-back-router-predictive_back)
7. [Room Database, Nested Savepoint Bitset Stack & Live DAOs (`room_db`, `room_invalidation`, `room_dao`)](#7-room-database-nested-savepoint-bitset-stack--live-daos-room_db-room_invalidation-room_dao)
8. [Offline-First Synchronization Engine (`NetworkBoundResource`) (`room_sync`)](#8-offline-first-synchronization-engine-networkboundresource-room_sync)
9. [Reactive DataSources & SQL-Injection-Safe Room Paging (`data_source`, `room_paging`)](#9-reactive-datasources--sql-injection-safe-room-paging-data_source-room_paging)
10. [Headless Reactive Forms, CVA, Async Tickets & Wizards (`cva`, `form_*`)](#10-headless-reactive-forms-cva-async-tickets--wizards-cva-form_)
11. [Cross-Platform Preferences Backends & Authenticated Cryptography (`preferences`)](#11-cross-platform-preferences-backends--authenticated-cryptography-preferences)
12. [Headless Internationalization & Year-2038-Proof Formatters (`i18n`)](#12-headless-internationalization--year-2038-proof-formatters-i18n)
13. [Downstream Toolkit Integration Architecture](#13-downstream-toolkit-integration-architecture)

---

## 1. Core Architectural Philosophy & Strict C89 Invariants

`c-frontend-core` extracts the entire client-side state, routing, data access, synchronization, pagination, validation, storage, and localization stack into a **zero-rendering headless C89 runtime**. Every design decision obeys five hard constraints:

### 1.1 Strict ISO C90 (ANSI C89) ABI & Toolchain Compatibility
- **Language Dialect**: Compiled with `-ansi -pedantic -Wdeclaration-after-statement` on GNU/Clang frontends and `/W4 /WX` on MSVC (from Visual Studio 2005 `_MSC_VER == 1400` up to Visual Studio 2026).
- **Top-of-Scope Variable Declarations**: Every local variable is declared at the top of its lexical block prior to any executable statement. Zero `//` single-line comments, zero VLAs, zero C99 designated initializers, and zero compound literals exist anywhere in `include/`, `src/`, or `tests/`.
- **Legacy MSVC Fixed-Width Integer Shims**: [`include/cfc/types.h`](include/cfc/types.h) conditionally defines `int8_t`..`uint64_t` over `__int8`..`__int64` when `_MSC_VER < 1600` (prior to Visual Studio 2010's `<stdint.h>`), and includes `<stdint.h>` otherwise.
- **Named Unions & 32-Bit Alignment Parity**: Anonymous unions are avoided for MSVC 2005 strict C89 compatibility ([`cfc_signal_payload_u`](include/cfc/signals.h), [`cfc_form_node_handle_u`](include/cfc/form_control.h)). Polymorphic base headers such as `cfc_graph_node_t` and `cfc_arena_slice_hdr_u` include an explicit `double align_pad` member so 8-byte `double` / `int64_t` payloads remain naturally 8-byte aligned on 32-bit x86, ARM32, and WASM32 targets.
- **Portable `printf` Specifiers**: [`include/cfc/types.h`](include/cfc/types.h) abstracts 32-bit, 64-bit, and `size_t` format specifiers (`CFC_INT32_FMT`, `CFC_INT64_FMT`, `CFC_SIZE_FMT`) paired with value-cast macros (`CFC_CAST_INT32`, `CFC_CAST_INT64`, `CFC_CAST_SIZE`), seamlessly selecting `"%I64d"` on MSVC/Win32 MSVCRT, `"%ld"` on LP64 Unix, and `"%lld"` on MinGW ANSI stdio.
- **Zero `<windows.h>` Policy**: No header or translation unit in `cfc` includes `<windows.h>`. Platform OS primitives (threads, sockets, filesystem permissions) are delegated to `c-abstract-http` and `c-fs`, eliminating macro collisions (`min`, `max`, `ERROR`, ` near`, `far`) and drastically accelerating Windows build times.
- **Header Hygiene**: Every public header wraps its `#include` block in a single `/* clang-format off */` / `/* clang-format on */` pair to preserve deterministic include ordering, wraps declarations in a single outer `#ifdef __cplusplus` / `extern "C"` guard, and annotates exported symbols with `CFC_EXPORT` (`__declspec(dllexport)` / `__declspec(dllimport)` on Windows shared builds; `__attribute__((visibility("default")))` with `-fvisibility=hidden` on ELF/Mach-O).

### 1.2 Headless Inversion of Control
`cfc` owns **zero pixels, zero widget trees, zero DOM nodes, and zero OS event loops**. Every external interaction crosses a minimal C89 function-pointer vtable or reactive signal:

| Seam | VTable / Handle | Responsibility |
| :--- | :--- | :--- |
| Heap / Arena Memory | [`cfc_allocator_t`](include/cfc/memory.h) | Routes allocations to CRT `malloc`, toolkit allocators (`cmn_malloc`), or `cfc_arena_t`. |
| Thread Marshaling | [`cfc_ui_dispatcher_t`](include/cfc/sync.h) | Queues reactive effects, DB invalidations, and async form completions onto the host UI thread. |
| Screen Mounting | [`cfc_view_ops_t`](include/cfc/router.h) | Mounts, unmounts, and destroys opaque `void *view` screen instances inside an opaque `void *host_container`. |
| Input Widget Binding | [`cfc_cva_t`](include/cfc/cva.h) | Synchronizes native or custom input widgets two-way with `cfc_form_control_t`s. |
| Browser URL History | [`cfc_router_history_bridge_t`](include/cfc/router.h) | Synchronizes `window.history.pushState`/`replaceState` and `popstate` events on WASM or custom hosts. |
| Web KV Storage | [`cfc_wasm_storage_vtable_t`](include/cfc/preferences.h) | Bridges `CFC_PREFS_BACKEND_WASM_STORAGE` to browser `localStorage` (`EM_JS`) or custom KV engines. |

---

## 2. Unified Error Domain, Total Percolation & AST Static Verification

### 2.1 Output-Pointer ABI & `cfc_error_e`
Rather than returning nullable pointers, sentinel `-1` integers, or thread-local `errno` state, **100% of `c-frontend-core` functions and user callback signatures** return [`cfc_error_e`](include/cfc/error.h) and write computed outputs through validated pointer parameters:

```c
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_signal_int32_get(cfc_signal_t *sig, int32_t *out_val);
```

Every function returning `cfc_error_e` carries `CFC_NO_DISCARD`, and every function-pointer `typedef` carries `CFC_NO_DISCARD_FN_PTR`.

### 2.2 Earliest-Error-Preserving Teardown Combinators (`*_acc_destroy`)
In strict error-percolating C89, cleanup paths (unlocking mutexes, finalizing SQL statements, freeing multiple buffers, detaching child nodes) must execute unconditionally even after an earlier step has failed, **without** discarding cleanup return codes via `(void)` casts and **without** overwriting the root-cause error code.

Subsystems implement small internal error-accumulating combinators (such as `cfc_room_err_acc_destroy`, `cfc_room_free_acc_destroy`, `cfc_room_mutex_unlock_destroy`, `cfc_form_err_acc_destroy`, `cfc_pref_err_acc_destroy`, and `cfc_router_err_acc_destroy`):

```c
/* Preserves prev_err if already non-OK; otherwise captures next_err */
CFC_NO_DISCARD cfc_error_e
cfc_room_err_acc_destroy(cfc_error_e next_err, cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}
```

This guarantees:
1. Every cleanup call's `CFC_NO_DISCARD` return value is inspected and folded.
2. If the primary operation failed with `CFC_ERR_DB` and subsequent cleanup succeeded with `CFC_OK`, `CFC_ERR_DB` is returned.
3. If the primary operation succeeded with `CFC_OK` but `cfc_mutex_unlock` or `finalize` failed during teardown, that teardown error is faithfully percolated to the caller.

### 2.3 `libclang` AST Verification Gates
Three static AST passes from [`SamuelMarks/c-ci`](https://github.com/SamuelMarks/c-ci) run on `compile_commands.json` in CI and pre-commit:
1. **`check_enum_returns_clang.py`**: Verifies that functions across `include/` and `src/` return `cfc_error_e` rather than raw `int` or unchecked pointers.
2. **`check_no_discard_void_clang.py`**: Verifies that every enum-returning function is annotated `CFC_NO_DISCARD` and that **zero `(void)fn(...)` casts** discard error returns anywhere in `src/` or `tests/`.
3. **`check_error_percolation_clang.py`**: Traces variable assignments of `cfc_error_e` through the Clang AST to confirm every error code is checked and percolated rather than overwritten or ignored.

---

## 3. Layered Module Graph & Compile-Time Modular Decoupling

```mermaid
flowchart BT
    FND["Layer 0: Foundation (types, export, error, memory, arena, string_safe, sync)"]
    SIG["Layer 1: Signals DAG & State Registry (CFC_ENABLE_SIGNALS)"]

    RTR["Layer 2a: Router & Predictive Back (CFC_ENABLE_ROUTER)"]
    ROOM["Layer 2b: Room DB, InvalidationTracker & DAOs (CFC_ENABLE_ROOM)"]
    DS["Layer 2c: Abstract DataSource (CFC_ENABLE_DATA_SOURCE)"]
    FRM["Layer 2d: Forms, CVA, Validators & Wizard (CFC_ENABLE_FORMS)"]
    PREF["Layer 2e: Preferences & Encrypted Secrets (CFC_ENABLE_PREFERENCES)"]
    I18N["Layer 2f: Headless I18n & Formatters (CFC_ENABLE_I18N)"]

    SYNC["Layer 3a: Room Offline-First Sync & SSE/WS (CFC_ENABLE_ROOM)"]
    RPG["Layer 3b: Room Paging Bridge (CFC_ENABLE_DATA_SOURCE + CFC_ENABLE_ROOM)"]

    SIG --> FND
    RTR --> FND
    RTR -. "optional (!CFC_NO_SIGNALS)" .-> SIG
    ROOM --> FND
    ROOM -. "optional (!CFC_NO_SIGNALS)" .-> SIG
    DS --> FND
    DS -. "optional (!CFC_NO_SIGNALS)" .-> SIG
    FRM --> FND
    FRM -. "optional (!CFC_NO_SIGNALS)" .-> SIG
    FRM -. "optional (!CFC_NO_ROOM: c_orm_validate)" .-> ROOM
    PREF --> FND
    PREF -. "optional (!CFC_NO_SIGNALS)" .-> SIG
    PREF -. "optional (!CFC_NO_ROOM: SQLite & c_orm_oauth2)" .-> ROOM
    I18N --> FND
    I18N -. "optional (!CFC_NO_SIGNALS)" .-> SIG

    SYNC --> ROOM
    RPG --> DS
    RPG --> ROOM
```

### Graceful Cross-Module Degradation Rules
- **When `CFC_ENABLE_SIGNALS=OFF` (`CFC_NO_SIGNALS=1`)**:
  - `Router`, `PredictiveBack`, `Room`, `DataSource`, `Forms`, `Wizard`, `Preferences`, and `I18n` remain **100% functional** via synchronous getters, callbacks, and `InvalidationTracker` subscriptions.
  - Signal accessor functions (e.g., `cfc_room_invalidation_get_table_signal`, `cfc_room_dao_observe_all`, `cfc_data_source_get_state_signal`, `cfc_form_control_get_value_signal`, `cfc_preferences_observe_key`, `cfc_i18n_get_locale_signal`) remain ABI-present (where applicable) and deterministically return `CFC_ERR_UNSUPPORTED` (after validating `NULL` pointer arguments with `CFC_ERR_INVAL`).
- **When `CFC_ENABLE_ROOM=OFF` (`CFC_NO_ROOM=1`)**:
  - `c-orm` is not fetched or linked.
  - `src/preferences_crypto.c` automatically switches from `c_orm_oauth2_encrypt_token` / `decrypt_token` to an **embedded, self-contained strict-C89 RFC 8439 ChaCha20 + FIPS 180-4 SHA-256 + RFC 2104 HMAC-SHA256 Encrypt-then-MAC** engine so `cfc_preferences_set_secret` and `cfc_preferences_get_secret` retain full authenticated encryption even without `c-orm`!

---

## 4. Foundation Layer Internals (`memory`, `arena`, `string_safe`, `sync`)

### 4.1 Three-Tier Allocator Resolution & Overflow Safety (`src/memory.c`)
Every `cfc` object stores a value-copied `cfc_allocator_t custom_alloc` alongside an active pointer `const cfc_allocator_t *alloc` (`&obj->custom_alloc` when injected, or `NULL` for the process-wide default allocator).
1. **Per-Object / Per-Node Allocator** (highest precedence)
2. **Container / Signal-Graph Allocator** (inherited by nodes created inside a `cfc_signal_graph_t`)
3. **Process-Wide Default Allocator** (`cfc_allocator_set_default`, defaulting to standard CRT `malloc`/`realloc`/`free`)

Key memory invariants:
- **Zero-Byte Normalization**: `cfc_alloc_malloc(alloc, 0, &ptr)` and `cfc_alloc_realloc(alloc, p, 0, &ptr)` normalize `size = 1` so C89 implementation-defined `malloc(0) == NULL` behavior never triggers false `CFC_ERR_NOMEM` errors.
- **Multiplication Overflow Guard**: `cfc_alloc_calloc(alloc, count, size, &ptr)` checks `size != 0 && count > ((size_t)-1) / size` prior to multiplication, returning `CFC_ERR_OVERFLOW`.
- **Dangling-Pointer Elimination**: `cfc_alloc_free(alloc, &ptr)` and every `cfc_*_destroy(&handle)` take a double pointer and nullify `*handle = NULL` prior to returning.

### 4.2 Hierarchical Bump Arena & Slice-Header VTable Adapter (`src/arena.c`)
`cfc_arena_t` manages a dynamically growing array of `cfc_arena_block_t` descriptors (`uint8_t *data`, `size_t capacity`, `size_t used`):
- **Power-of-Two Alignment**: `cfc_arena_alloc(arena, size, alignment, &out)` validates `(alignment & (alignment - 1)) == 0`, computes the upward-aligned offset within `blocks[current_block]`, reuses any pre-existing subsequent blocks left behind after `cfc_arena_reset` or `cfc_arena_restore`, and only calls `cfc_arena_push_block` when existing capacity is exhausted.
- **Oversized Allocations**: Requests exceeding `default_block_size` (default `4096` bytes) allocate a dedicated exact-fit block (`alloc_cap = min_cap`), preventing fragmentation of standard blocks.
- **O(1) Savepoints**: `cfc_arena_savepoint_t` records `{block_index, offset}` by value. `cfc_arena_restore` rewinds `used = 0` on intermediate blocks `(sp.block_index, current_block]` and restores `blocks[sp.block_index].used = sp.offset` without touching the backing heap.
- **`cfc_arena_as_allocator` Prefix Header**: Standard `realloc(ptr, new_size)` does not pass the old allocation size. To allow any `cfc` subsystem (such as `cfc_router_t`, `cfc_i18n_t`, or `cfc_signal_graph_t`) to run directly inside an arena via `cfc_allocator_t`, `cfc_arena_adapter_malloc_cb` prepends an 8-byte-aligned `cfc_arena_slice_hdr_u` storing `payload_size` immediately before the returned pointer. On `realloc_fn`, `cfc_arena_adapter_realloc_cb` reads `(((const cfc_arena_slice_hdr_u *)ptr) - 1)->payload_size`, bumps a fresh slice, copies `min(old_size, new_size)` bytes, and treats `free_fn` as a deterministic `CFC_OK` no-op.

### 4.3 Synchronization, UI Dispatcher & Fault-Injection Seams (`src/sync.c`)
- **`cfc_mutex_t`**: Wraps `AbstractHttpMutex` (`CRITICAL_SECTION` on Win32, `pthread_mutex_t` on POSIX). When built with `-DCFC_THREADING=Single-threaded` (`CFC_SINGLE_THREADED=1`) or instantiated with `CFC_SYNC_SINGLE_THREADED`, lock/unlock operations compile to branch-minimal `CFC_OK` no-ops.
- **`cfc_ui_dispatcher_t`**: Decouples background worker threads from main-thread UI mutations. `cfc_ui_dispatch(dispatcher, task_fn, task_arg)` executes `task_fn(task_arg)` synchronously inline when `dispatcher == NULL || dispatcher->dispatch_fn == NULL`, or delegates to `dispatcher->dispatch_fn(task_fn, task_arg, dispatcher->ui_ctx)`.
- **Deterministic Test Fault Injection (`#ifdef CFC_TESTING`)**:
  - `cfc_mock_alloc_set(1, N)` permits `N` successful CRT allocations before deterministically failing allocation `N + 1` with `CFC_ERR_NOMEM`.
  - `cfc_mock_mutex_fail_set(op, N)` targets `INIT`, `LOCK`, `UNLOCK`, or `FREE` individually after `N` calls, enabling unit tests to exercise every rollback and cleanup branch at 100.0% branch coverage.

---

## 5. Reactive Signals DAG & Glitch-Free Topological Engine (`signals`, `state_registry`)

### 5.1 C89 Structural Polymorphism (`src/signals.c`)
Writable signals (`struct cfc_signal`), derived computed nodes (`struct cfc_computed`), and side-effects (`struct cfc_effect`) all embed `cfc_graph_node_t base` at **byte offset `0`**, enabling the dependency graph engine to traverse heterogeneous DAG edges uniformly without C++ virtual inheritance:

```text
+---------------------------------------------------------------+
| cfc_graph_node_t base (offset 0)                              |
|   graph, kind (SIGNAL | COMPUTED | EFFECT), dependents[],     |
|   mark (0=unvisited, 1=visiting, 2=visited),                  |
|   is_evaluating, batch_dirty, align_pad (8-byte alignment)    |
+---------------------------------------------------------------+
| Subtype-Specific Fields:                                      |
| - cfc_signal   : type, value, equality_fn, destructor_fn      |
| - cfc_computed : type, cached_value, compute_*_fn, userdata   |
| - cfc_effect   : effect_fn, on_cleanup_fn, dispatcher, has_run|
+---------------------------------------------------------------+
```

### 5.2 Dynamic Dependency Auto-Tracking
Each `cfc_signal_graph_t` maintains `current_tracker` (pointing to the currently evaluating `COMPUTED` or `EFFECT` node) and `untracked_depth`:
1. Before evaluating a `COMPUTED` or `EFFECT` node `T`, the graph removes `T` from every upstream node's `dependents[]` list, pushes the previous `current_tracker` onto the C call stack, and sets `graph->current_tracker = T`.
2. Whenever `cfc_signal_get` or `cfc_computed_get` is called while `current_tracker != NULL` and `untracked_depth == 0`, an outgoing edge `source -> current_tracker` is recorded (deduplicated).
3. Conditional expressions (e.g., `use_metric ? celsius_sig : fahrenheit_sig`) automatically unsubscribe from inactive branches on subsequent evaluations—preventing wasted recomputations and stale wakeups.

### 5.3 Glitch-Free Diamond Propagation via 3-Color Post-Order DFS
Naive push-based observer systems suffer from **reactive glitches** in diamond topologies:

```mermaid
flowchart LR
    A["Signal A"] --> B["Computed B (A * 2)"]
    A --> C["Computed C (A + 10)"]
    B --> D["Computed / Effect D (B + C)"]
    C --> D
```

If `A` changes from `1` to `2`, an eager depth-first observer notification would evaluate `B` (`4`), immediately evaluate `D` with **stale `C` (`11`)** producing a transient glitch (`15`), then evaluate `C` (`12`), and evaluate `D` a **second time** (`16`).

`cfc` eliminates glitches completely via a two-phase topological pass in `src/signals.c`:
1. **Equality Gate**: `cfc_signal_set` compares the candidate value against `sig->value` using `equality_fn` (or type-aware structural comparison, including `strcmp` for `CFC_SIGNAL_TYPE_STRING`). Equal writes short-circuit immediately (`CFC_OK`).
2. **Batch Check**: If `graph->batch_depth > 0`, `sig->base.batch_dirty = 1` is recorded and propagation defers until the outermost `cfc_signal_batch_end` collects all dirty roots.
3. **3-Color DFS Topological Sort (`cfc_dfs_topo`)**:
   - Starting from mutated root(s), DFS colors active ancestors `mark = 1` (`visiting`) and completed nodes `mark = 2` (`visited`), appending nodes to `sorted[]` in post-order.
   - Encountering `mark == 1` immediately aborts with **`CFC_ERR_CYCLE`**.
4. **Reverse Post-Order Evaluation**: Iterating `sorted[]` in reverse post-order guarantees every upstream dependency (`B` and `C`) finishes recomputing its `cached_value` **before** any shared downstream node (`D`) is evaluated—evaluating `D` **at most once** per transaction!

### 5.4 Lock-Drop Callback Protocol
To prevent deadlocks on non-recursive OS mutexes when user `compute_fn`, `effect_fn`, `on_cleanup_fn`, or `cfc_ui_dispatcher_t` callbacks call back into `cfc_signal_get` / `cfc_computed_get` / `cfc_signal_set`:
- `cfc_eval_reactive_node` unlocks `graph->mutex` immediately prior to invoking user callbacks (`cfc_invoke_computed_unlocked`, `on_cleanup_fn`, `effect_fn`, or `cfc_ui_dispatch`) and re-acquires `graph->mutex` immediately upon return to commit `cached_value` and restore `current_tracker`.

---

## 6. View-Agnostic Router, HTML5 History Bridge & Predictive Back (`router`, `predictive_back`)

### 6.1 URI Normalization, RFC 3986 Decoding & Segment Matching (`src/router_match.c`)
1. **Deep-Link Scheme Normalization (`cfc_router_normalize_uri`)**:
   - Strips custom URI schemes (`myapp://...`). If an authority + path is present (`myapp://host/users/42`), normalizes to `/users/42`; if the link is scheme-relative (`myapp://login`), normalizes to `/login`.
   - Splits `?query` and `#fragment`, collapsing redundant slashes and applying `strict_trailing_slash` rules.
2. **Percent-Decoding (`cfc_router_percent_decode`)**:
   - Decodes `%XX` hex octets (`plus_as_space == CFC_TRUE` for query parameters, `CFC_FALSE` for path segments).
   - Rejects truncated `%` / non-hex `%ZZ` and **embedded NUL bytes (`%00`)** with `CFC_ERR_PARSE`, preventing C-string truncation attacks.
3. **Segment Pattern Matching (`cfc_router_match_pattern`)**:
   - Matches static segments (`/settings/security`), named parameter segments (`:id`, `:post_id`), and catch-all tail wildcards (`*filepath` or `/*`).
   - Populates `cfc_route_request_t` with **both** keyed parameter lookup (`cfc_route_request_get_param(req, "id", &val)`) and a contiguous positional `const char *const *` array (`cfc_route_request_get_positional_params`) for zero-copy `cmn` adapter shims.

### 6.2 Navigation Stack, Retention Policies & Guard Pipeline (`src/router_stack.c`)
`struct cfc_router` maintains a contiguous history array `stack[0 .. stack_total - 1]` with cursor `active_depth` (`1`-based index of the current screen, `0` when empty):
- **`back` / `forward` Branching**: `cfc_router_back` decrements `active_depth` while preserving `[active_depth .. stack_total - 1]` as the forward history branch. A subsequent `cfc_router_navigate` prunes and destroys all forward entries `>= active_depth` before pushing the new entry.
- **View Retention Modes**:
  - `CFC_STACK_DESTROY_ON_PUSH`: Calls `unmount_fn` + `destroy_fn` on the outgoing view when pushing, setting `entry.view = NULL`, and re-invokes the route's `factory_fn` to recreate the view upon `back`/`forward`.
  - `CFC_STACK_KEEP_ALIVE_ON_PUSH`: Calls `unmount_fn` only, retaining `entry.view` in memory for instant re-mounting via `mount_fn` upon `back`/`forward` until the entry is pruned, replaced, or the router is destroyed.

```mermaid
sequenceDiagram
    participant App as Caller
    participant R as cfc_router_t
    participant GD as can_deactivate Guards
    participant GA as can_activate Guards
    participant F as cfc_route_factory_fn
    participant V as cfc_view_ops_t
    participant H as Platform History Bridge

    App->>R: cfc_router_navigate("/admin")
    loop Up to max_redirect_hops (default 8)
        R->>GD: Evaluate deactivate guards(from_path, candidate_path)
        alt CFC_GUARD_BLOCK
            GD-->>R: Abort (CFC_ERR_GUARD_BLOCKED)
        else CFC_GUARD_REDIRECT
            GD-->>R: Hop to redirect_buf
        else CFC_GUARD_ALLOW
            R->>GA: Evaluate activate guards(from_path, candidate_path)
            alt CFC_GUARD_BLOCK
                GA-->>R: Abort (CFC_ERR_GUARD_BLOCKED)
            else CFC_GUARD_REDIRECT
                GA-->>R: Hop to redirect_buf
            end
        end
    end
    Note over R: If hops > max_redirect_hops -> CFC_ERR_REDIRECT_LOOP
    R->>F: factory_fn(req, userdata, &new_view)
    R->>V: unmount_fn(old_view) [+ destroy_fn if DESTROY_ON_PUSH]
    R->>V: mount_fn(host_container, new_view)
    R->>H: push_state_fn(js_escaped_uri) [unless suppress_bridge_emit]
    R->>R: Emit path_signal, can_go_back_signal, can_go_forward_signal
```

### 6.3 JS-Injection-Safe HTML5 History Bridge (`src/router_wasm.c`)
On Emscripten (`__EMSCRIPTEN__`), `cfc_router_install_platform_hooks` registers an `EM_JS` bridge synchronizing `window.history.pushState` / `replaceState` and a browser `popstate` listener:
- Before passing any URI to JavaScript, `cfc_router_escape_js_string` escapes `\`, `'`, `"`, `\r`, `\n`, and ASCII control bytes `< 0x20` into `\xHH` escapes—preventing reflected DOM XSS via deep-link URLs.
- External `popstate` events invoke `cfc_router_on_platform_popstate`, setting `router->suppress_bridge_emit = CFC_TRUE` during transition execution so browser back/forward navigation does not echo a redundant `pushState` back to `window.history`.

### 6.4 Predictive Back Gesture State Machine (`src/predictive_back.c`)

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Tracking : on_pointer_down within active edge AND (router == NULL OR can_go_back)
    Idle --> Idle : on_pointer_down outside edge zone
    Tracking --> Tracking : on_pointer_move (clamp dx / screen_width to [0.0, 1.0], emit progress_signal)
    Tracking --> Idle : on_pointer_cancel (emit progress = 0.0)
    Tracking --> Idle : on_pointer_up [progress < commit_threshold] (cancel, emit progress = 0.0)
    Tracking --> Committed : on_pointer_up [progress >= commit_threshold]
    Committed --> Idle : Reset progress = 0.0, emit commit_signal, invoke cfc_router_back(router)
```

When `edge == CFC_SWIPE_EDGE_START`, the trigger zone automatically flips between `[0, edge_width_px]` (LTR) and `[screen_width_px - edge_width_px, screen_width_px]` (RTL, matching `cfc_i18n_get_rtl_signal`).

---

## 7. Room Database, Nested Savepoint Bitset Stack & Live DAOs (`room_db`, `room_invalidation`, `room_dao`)

### 7.1 Database Lifecycle, Migrations & Snapshots (`src/room_db.c`)
- **Schema Versioning**: `cfc_room_db_open` maintains `_cfc_room_master(id INTEGER PRIMARY KEY CHECK (id = 1), schema_version INTEGER NOT NULL)`. It runs `c_orm_migration_init_table` + `c_orm_migrate_all` (from an in-memory `c_orm_migration_t[]` array or a filesystem `migrations_dir`). If the database version exceeds or cannot reach `config->schema_version`:
  - When `fallback_to_destructive_migration == CFC_FALSE`, open aborts cleanly with `CFC_ERR_CONFLICT`.
  - When `fallback_to_destructive_migration == CFC_TRUE`, user tables are dropped, `target_schema_ddl` is re-applied, and `_cfc_room_master` is updated to `schema_version`.
- **WASM / Portable Snapshots**: `cfc_room_db_export_file` prepares parent directories via `c-fs` and executes SQLite `VACUUM INTO` to write an atomic snapshot of `:memory:` or WAL databases; `cfc_room_db_import_file` attaches and copies schema + rows from disk into `:memory:` (ideal for Emscripten IDBFS/OPFS persistence) and calls `cfc_room_invalidation_notify_all` to refresh all live UI observers.

### 7.2 Nested Savepoint Stack & Dynamic-Bitset `InvalidationTracker` (`src/room_invalidation.c`)
Unlike fixed 64-bit integer masks that cap databases at 64 tables, `struct cfc_room_invalidation` dynamically allocates `bitset_words` (`uint64_t *`) per observer and per active transaction nesting level (`tx_dirty_stack[0 .. tx_depth - 1]`):

```text
tx_depth == 0 (Autocommit):
  DAO mutation -> mark table slot -> immediately increment table version_signal & fire observers

tx_depth == 1 (Outer Transaction: SQL BEGIN TRANSACTION):
  tx_dirty_stack[0] = [0000...0100]  <-- mutations OR dirty bits into frame 0 (zero observer calls!)

  tx_depth == 2 (Nested Scope: SQL SAVEPOINT _cfc_sp_2):
    tx_dirty_stack[1] = [0001...0000]
    - On inner ROLLBACK TO SAVEPOINT: tx_dirty_stack[1] is zeroed and discarded! Frame 0 untouched.
    - On inner RELEASE SAVEPOINT:     tx_dirty_stack[0] |= tx_dirty_stack[1].

  On outermost COMMIT (depth 1 -> 0):
    Flush tx_dirty_stack[0] ONCE (marshaled via ui_dispatcher if configured):
      1. Increment monotonic INT64 version_signal for each dirty table slot.
      2. Invoke each cfc_room_observer_t whose (watch_bits & dirty_bits) != 0 with its matched table names.
```

### 7.3 Doubly-Linked DAOs & Live Observed Queries (`src/room_dao.c`)
- **Order-Independent Teardown**: Every `cfc_room_dao_t` links into `db->dao_head` (`prev`/`next`). If the application calls `cfc_room_db_close(&db)` while DAOs still exist, `cfc_room_dao_detach_from_db_destroy` safely unsubscribes all observed queries and sets `dao->db = NULL` so a later `cfc_room_dao_destroy(&dao)` never dereferences freed database memory.
- **Live Queries (`observe_by_id_int32` & `observe_all`)**: Each `cfc_room_observed_query_t` owns a `CFC_SIGNAL_TYPE_POINTER` signal and subscribes to `InvalidationTracker` for `dao->meta->name`. Upon every committed table mutation, the query re-hydrates a fresh entity or `cfc_room_array_t` snapshot and updates the signal (invoking the previous snapshot's destructor automatically).

---

## 8. Offline-First Synchronization Engine (`NetworkBoundResource`) (`room_sync`)

### 8.1 Non-Intrusive SQLite Metadata Schema (`src/room_sync.c`)
Attaching `cfc_room_sync_create` to any `cfc_room_dao_t` requires **zero sync-specific columns on user domain tables**. Instead, two internal metadata tables are bootstrapped automatically on the Room database:

```sql
CREATE TABLE IF NOT EXISTS _cfc_room_sync_outbox (
    table_name       TEXT NOT NULL,
    pk_text          TEXT NOT NULL,
    sync_state       INTEGER NOT NULL,
    local_updated_at INTEGER NOT NULL,
    base_etag        TEXT,
    retry_count      INTEGER NOT NULL DEFAULT 0,
    last_error       TEXT,
    PRIMARY KEY (table_name, pk_text)
);

CREATE TABLE IF NOT EXISTS _cfc_room_sync_cursor (
    table_name       TEXT PRIMARY KEY,
    last_sync_cursor TEXT,
    last_etag        TEXT,
    last_synced_at   INTEGER NOT NULL DEFAULT 0
);
```

### 8.2 Offline Outbox Coalescing State Machine
While `sync->suppress_outbox == CFC_FALSE`, local DAO mutations (`insert`, `upsert`, `update`, `delete`, `delete_all`) automatically transition per-row outbox states so redundant offline edits collapse into minimal network traffic:

```mermaid
stateDiagram-v2
    [*] --> CLEAN : Initial / Remote Pull / Successful Push
    CLEAN --> LOCAL_CREATED : Local Insert
    CLEAN --> LOCAL_UPDATED : Local Update / Upsert
    CLEAN --> LOCAL_DELETED : Local Delete (tombstone retained)

    LOCAL_CREATED --> LOCAL_CREATED : Local Update (stays single POST!)
    LOCAL_CREATED --> [*] : Local Delete (purged from outbox; never existed on server!)

    LOCAL_UPDATED --> LOCAL_UPDATED : Local Update
    LOCAL_UPDATED --> LOCAL_DELETED : Local Delete (converts to DELETE tombstone)

    LOCAL_DELETED --> LOCAL_UPDATED : Local Re-Insert / Upsert with same PK

    LOCAL_CREATED --> CONFLICT : HTTP 409/412 (unresolved)
    LOCAL_UPDATED --> CONFLICT : HTTP 409/412 or Dirty Pull Collision (unresolved)
    LOCAL_DELETED --> CONFLICT : HTTP 409/412 (unresolved)
    CONFLICT --> CLEAN : Resolved (SERVER_WINS / CLIENT_WINS / MERGED)
```

### 8.3 Three-Tier `cdd-c` Struct <-> JSON Hydration Pipeline (`src/room_sync_json.c`)
`cfc_room_json_entity_to_string`, `cfc_room_json_entity_from_string`, `cfc_room_json_entity_merge_patch`, and `cfc_room_json_parse_collection` serialize and hydrate arbitrary C89 structs without `parson` via three prioritized tiers:
1. **Tier 1 — Generated / Custom Callbacks**: `codec->to_json_fn` and `codec->from_json_fn` (such as `cdd-c` codegen `<struct>_to_json` / `<struct>_from_json`).
2. **Tier 2 — `cdd-c` Runtime Reflection**: `codec->reflect_type` (`struct cdd_type_info`), supporting nested structs, arrays, and RFC 7396 `cdd_reflect_apply_merge_patch`.
3. **Tier 3 — Zero-Config `c-orm` Metadata Introspection**: Iterates `dao->meta->columns` (`INT32`, `INT64`, `FLOAT`, `DOUBLE`, `BOOL`, `STRING`, nullable fields) bridging `c_orm_get_field_value` / `c_orm_set_field_value` directly to `c_cdd/json_dom.h`.

Collection responses transparently accept both bare JSON arrays (`[{...}, {...}]`) and paginated cursor envelopes (`{"items": [{...}], "next_cursor": "tok_2"}`).

### 8.4 Bidirectional Push/Pull, OAuth2 401 Refresh, Conflicts & Real-Time SSE/WS

```mermaid
sequenceDiagram
    participant App as Application
    participant Sync as cfc_room_sync_t
    participant DB as cfc_room_db_t (Outbox + Table)
    participant Auth as OAuth2 Endpoint
    participant API as REST / SSE / WS Server

    App->>Sync: cfc_room_sync_run(sync)
    Note over Sync: is_syncing_signal = CFC_TRUE
    opt Pre-flight expired token (!c_orm_oauth2_is_token_valid)
        Sync->>Auth: POST grant_type=refresh_token
        Auth-->>Sync: Rotated access_token (+ optional secure disk persist)
    end

    rect rgb(235, 245, 255)
        Note over Sync,API: Phase 1: Push Dirty Outbox Rows
        loop Each dirty row (check CmpProgressBinding.cancel_requested)
            Sync->>API: POST (CREATED) | PUT/PATCH + If-Match (UPDATED) | DELETE (DELETED)
            alt HTTP 401 Unauthorized
                Sync->>Auth: POST grant_type=refresh_token
                Auth-->>Sync: New Bearer token
                Sync->>API: Retry request once
            end
            alt HTTP 200 / 201 / 204
                Sync->>DB: Hydrate canonical server response (suppress_outbox=TRUE) & mark CLEAN
            else HTTP 409 / 412 Conflict
                Sync->>Sync: Apply SERVER_WINS | CLIENT_WINS | LAST_WRITE_WINS | CUSTOM
            end
        end
    end

    rect rgb(240, 255, 240)
        Note over Sync,API: Phase 2: Pull Paginated Remote Deltas
        loop Up to max_pull_pages (default 64)
            Sync->>API: GET ?since=<cursor> + If-None-Match: <last_etag>
            alt HTTP 304 Not Modified
                API-->>Sync: Fast-path CFC_OK (0 DB writes)
            else HTTP 200 OK
                API-->>Sync: JSON items[] + optional next_cursor + ETag
                Sync->>DB: Single Transaction: resolve dirty collisions, c_orm_upsert_batch, save cursor
                DB->>DB: Outermost Commit -> flush InvalidationTracker ONCE
            end
        end
    end
    Note over Sync: Update pending_dirty_count_signal, last_sync_error_signal, is_syncing_signal = CFC_FALSE
```

Real-time push channels (`src/room_sync_realtime.c`) wire `cfc_room_sync_sse_adapter_cb` (`http_sse.h`) and `cfc_room_sync_ws_adapter_cb` (`http_ws.h`) directly into `cfc_room_sync_handle_realtime_json`, supporting four real-time event actions:
- `{"table":"users","action":"invalidate"}` -> notifies `InvalidationTracker`.
- `{"table":"users","action":"pull"}` -> triggers delta `cfc_room_sync_pull`.
- `{"table":"users","action":"upsert","entity":{...}}` -> hydrates and applies single entity delta directly into SQLite (respecting dirty local outbox conflict policies).
- `{"table":"users","action":"delete","id":42}` -> applies remote deletion onto SQLite.

---

## 9. Reactive DataSources & SQL-Injection-Safe Room Paging (`data_source`, `room_paging`)

### 9.1 Rollback-Safe Abstract DataSource (`src/data_source.c`)
`cfc_data_source_t` decouples virtualized scrolling, table views, and data grids from backing storage:
- `cfc_data_source_set_sorts` and `cfc_data_source_set_filters` deep-copy candidate descriptor arrays first, swap them in tentatively, and invoke `apply_sort_fn` / `apply_filter_fn`. If the callback rejects a descriptor (e.g., unknown column or query failure), `cfc_data_source_t` **atomically restores the previous sort/filter arrays** and frees the failed candidate copies.
- `state_signal` emits `const cfc_data_source_state_t *` on loading transitions, page completions, and async `cfc_data_source_notify_error` failures; `data_signal` emits `void *page_data` (releasing superseded page buffers via `data_destructor_fn`).

### 9.2 Zero-SQL-Injection Room Paging Bridge (`src/room_paging.c`)
`cfc_room_paging_t` connects a `cfc_room_dao_t` directly to a managed `cfc_data_source_t`:
1. **Strict Column Whitelist**: Every `column_id` in `cfc_sort_descriptor_t` and `cfc_filter_descriptor_t` is matched byte-for-byte against `dao->meta->columns[i].name`. Any unknown or injected identifier (e.g., `"name; DROP TABLE users--"`) is rejected immediately with `CFC_ERR_INVAL` before SQL generation begins.
2. **Parameterized Query Compilation**: Validated columns are compiled via `c_orm_query_builder.h` using bound positional `?` parameters for all filter query values (`CONTAINS` -> `%val%`, `STARTS_WITH` -> `val%`, `EQUALS`, `GT`, `LT`), executing both `SELECT ... ORDER BY ... LIMIT ? OFFSET ?` and `SELECT COUNT(*) ...`.
3. **Live Auto-Reload**: `cfc_room_paging_create` subscribes to `cfc_room_invalidation_t` on `dao->meta->name`; any committed local CRUD or `room_sync` delta automatically re-queries the active `(offset, limit)` window and updates `data_signal` + `state_signal`.

---

## 10. Headless Reactive Forms, CVA, Async Tickets & Wizards (`cva`, `form_*`)

### 10.1 Re-Entrancy-Guarded ControlValueAccessor (`src/form_control.c`)
Two-way UI bindings classically risk infinite ping-pong loops (`set_value` -> `cva.write_value_fn` -> widget fires `on_change` -> `set_value` -> ...). `struct cfc_form_control` guards synchronization with `in_cva_update`:
- When the model mutates programmatically (`set_value`, `patch_value`, `reset`), `in_cva_update` is set to `CFC_TRUE` around `cva.write_value_fn`, suppressing any synchronous echo through `on_change`.
- When the user edits the UI widget and triggers `cfc_cva_change_cb`, `in_cva_update` suppresses echoing `write_value_fn` back into the widget that originated the edit while still updating signals, dirty state, and validators.

### 10.2 OS-Timer-Free Keystroke Debounce & Ticketed Async Validation
- **Deterministic Debounce**: When `debounce_ms > 0`, `cfc_form_control_set_value` transitions the control to `CFC_FORM_PENDING`, resets `debounce_remaining_ms = debounce_ms`, and invalidates any in-flight async ticket (`++ctrl->active_ticket`). The host frame loop or test harness calls `cfc_form_control_tick(ctrl, elapsed_ms)`—requiring **zero background OS timer threads** and making time-based form tests 100% deterministic.
- **Monotonic Async Tickets**: When synchronous validators pass and `async_validator_fn` is registered, `cfc_form_control_t` increments `uint64_t ticket = ++ctrl->active_ticket`, sets `status = CFC_FORM_PENDING`, and invokes `async_validator_fn(ctrl, value, ticket, userdata)`. When network responses arrive out of order via `cfc_form_control_complete_async_validation(ctrl, ticket_id, is_valid, msg)` (marshaled via `ui_dispatcher` if configured), any completion with `ticket_id != ctrl->active_ticket` is silently discarded as stale (`CFC_OK`).

### 10.3 Cycle-Checked Tree Aggregation & Wizard Gating (`src/form_group.c`, `src/form_wizard.c`)
`cfc_form_group_t` (keyed children) and `cfc_form_array_t` (indexed children) hold `cfc_form_node_t` tagged unions (`CONTROL`, `GROUP`, `ARRAY`):
- **Structural Integrity**: Attaching a node verifies single-parent ownership (`parent_ctx == NULL`, else `CFC_ERR_CONFLICT`) and recursively scans descendants (`cfc_fn_contains_container`) to forbid ancestor cycles (`CFC_ERR_CYCLE`).
- **Status Folding Precedence (`cfc_fn_finalize_agg_destroy`)**:
  1. `total_children == 0` -> `CFC_FORM_VALID`
  2. All children `CFC_FORM_DISABLED` (`enabled_count == 0`) -> `CFC_FORM_DISABLED`
  3. Any enabled child `CFC_FORM_INVALID` -> `CFC_FORM_INVALID`
  4. Any enabled child `CFC_FORM_PENDING` -> `CFC_FORM_PENDING`
  5. Otherwise -> `CFC_FORM_VALID`
- **Parent Cascade**: Child status transitions bubble upward via `parent_cb(parent_ctx)` through nested `FormArray` / `FormGroup` containers directly into `cfc_wizard_t`, updating `can_next_signal` in real time. Calling `cfc_wizard_next` flushes all debounce timers via `cfc_form_group_validate_all`; if the active step is not `VALID`/`DISABLED`, all fields on that step are marked touched (revealing UI validation messages) and `CFC_ERR_VALIDATION` is returned.

---

## 11. Cross-Platform Preferences Backends & Authenticated Cryptography (`preferences`)

### 11.1 Multi-Backend Storage Engine (`src/preferences.c`)
`struct cfc_preferences` maintains a canonical in-memory entry table (`cfc_pref_entry_t[]` covering `STRING`, `INT32`, `INT64`, `FLOAT64`, `BOOL`, `BINARY`, and `SECRET`) hydrated on `cfc_preferences_open` and persisted on `cfc_preferences_flush` (or every mutation when `auto_flush == CFC_TRUE`):
1. **`CFC_PREFS_BACKEND_MEMORY`**: Zero-I/O ephemeral store for unit tests and session caches.
2. **`CFC_PREFS_BACKEND_ROOM_SQLITE`**: Persists into `_cfc_preferences(pref_key TEXT PRIMARY KEY, pref_type INTEGER NOT NULL, pref_val TEXT, pref_blob BLOB)` inside either a borrowed application `cfc_room_db_t *` or a dedicated internally-managed `.db` file inside a single Room transaction.
3. **`CFC_PREFS_BACKEND_CFS_JSON`**: Serializes typed entries (encoding `BINARY` blobs as hex alongside explicit type tags) via `cdd-c` (`c_cdd/json_dom.h`), writes to `<file_path>.tmp`, applies `0600` permissions when secrets are present, and atomically renames over `<file_path>` via `c-fs` so power loss mid-write never corrupts existing preferences.
4. **`CFC_PREFS_BACKEND_WASM_STORAGE`**: Serializes the JSON envelope into browser `window.localStorage` under `file_path` (default `"_cfc_preferences"`) via `EM_JS` on Emscripten, or delegates to an injected `cfc_wasm_storage_vtable_t` on native/custom hosts.

### 11.2 Authenticated Secret Encryption & Zeroization (`src/preferences_crypto.c`)
- **Encrypt-then-MAC (`ChaCha20-HMAC-SHA256`)**: `cfc_preferences_set_secret` encrypts plaintexts with a fresh per-encryption nonce using 256-bit `ChaCha20` and authenticates `(nonce || ciphertext)` with `HMAC-SHA256` (delegating to `c_orm_oauth2_encrypt_token` when `CFC_ENABLE_ROOM=ON`, or the built-in RFC 8439 / FIPS 180-4 C89 implementation when `CFC_NO_ROOM` is active).
- **Constant-Time Tag Verification**: `cfc_preferences_get_secret` verifies the 32-byte HMAC tag in constant time before decrypting; any bit flip or truncation returns **`CFC_ERR_CRYPTO`** with `*out_plaintext = NULL`.
- **Filesystem Hardening & Dead-Store-Proof Scrubbing**: Storing any secret automatically restricts file-backed JSON and owned SQLite files to owner-only `0600` permissions via `cfs_permissions`. `cfc_secure_zero` writes zeroes through a `volatile unsigned char *` pointer loop so aggressive compilers and LTO (`-DCFC_LTO=ON`) cannot elide plaintext scrubbing prior to `free()`. On `cfc_preferences_close`, even stored hex ciphertexts in memory are scrubbed before deallocation.

---

## 12. Headless Internationalization & Year-2038-Proof Formatters (`i18n`)

### 12.1 Zero-`setlocale` Isolation & 4-Tier BCP-47 Resolution (`src/i18n.c`)
Standard C `<locale.h>` `setlocale()` mutates process-wide global state, breaks thread safety, and alters `strtod`/`sprintf` decimal points underneath JSON and SQL serializers. `cfc_i18n_t` is **100% self-contained and never calls `setlocale()`**:
- **Nested JSON Flattening**: `cfc_i18n_load_catalog_json` recursively walks `cdd-c` JSON objects, joining nested object keys with `'.'` so `{"auth": {"login": {"btn": "Sign in"}}}` and `{"auth.login.btn": "Sign in"}` normalize into identical O(N)-scan / compact dot-delimited catalog entries.
- **4-Tier Fallback Lookup (`cfc_i18n_get`)**: Given active locale `"fr-CA"` and fallback locale `"en-US"`, lookup searches:
  1. Exact active locale (`"fr-CA"`)
  2. Active primary language subtag (`"fr"`)
  3. Exact fallback locale (`"en-US"`)
  4. Fallback primary language subtag (`"en"`)
- **Script-Precedence RTL Detection (`cfc_i18n_is_rtl_locale`)**: Inspects explicit ISO 15924 4-letter script subtags first (`-Arab`, `-Hebr`, `-Thaa`, `-Syrc` -> `CFC_TRUE`; `-Latn`, `-Cyrl` -> `CFC_FALSE`, correctly handling e.g. `"az-Arab"` as RTL and `"ar-Latn"` as LTR!), falling back to primary RTL language subtags (`ar`, `he`, `iw`, `fa`, `ur`, `yi`, `ji`, `dv`, `ps`, `ku`, `sd`, `ug`).

### 12.2 CLDR Plural Rules & 64-Bit Civil Calendar Math (`src/i18n_format.c`)
- **CLDR Cardinal Plurals**: Classifies integer counts into `ZERO`, `ONE`, `TWO`, `FEW`, `MANY`, and `OTHER` across Arabic (`0`, `1`, `2`, `n%100 in 3..10`, `n%100 in 11..99`), East/West Slavic (`ru`, `uk`, `pl`, `cs`, `sr`, `hr`), French/Portuguese (`0..1 -> ONE`), and Germanic/Romance/default Western rules.
- **Year-2038-Proof 64-Bit Date Formatting**: `cfc_i18n_format_date` takes signed 64-bit `epoch_ms` (supporting timestamps centuries before `1970` and millennia past `2038-01-19T03:14:07Z`) and performs pure 64-bit Euclidean proleptic Gregorian civil-from-days arithmetic—completely avoiding 32-bit `time_t` and non-reentrant `gmtime()`.

---

## 13. Downstream Toolkit Integration Architecture

`c-frontend-core` is designed so both retained-mode OS widget toolkits and immediate-mode custom renderers share identical application logic while supplying ~50-line adapter glue layers:

| Architectural Seam | `c-multiplatform-native` (`cmn` — Native OS Widgets) | `c-multiplatform` (`ui_*` — W3C CSS Custom Renderer) |
| :--- | :--- | :--- |
| **Memory (`cfc_allocator_t`)** | Injects `cmn_malloc` / `cmn_realloc` / `cmn_free` | Injects `C_MULTIPLATFORM_MALLOC` or frame/component `cfc_arena_t` |
| **UI Thread (`cfc_ui_dispatcher_t`)** | Posts onto Win32 `PostMessage`, Cocoa `dispatch_async(main)`, GTK `g_idle_add`, or Android `ALooper` | Enqueues task onto `ui_execution_context` frame queue |
| **Router (`cfc_view_ops_t`)** | `CFC_STACK_DESTROY_ON_PUSH` calling `cmn_widget_set_parent` & `cmn_widget_destroy` | `CFC_STACK_KEEP_ALIVE_ON_PUSH` or `DESTROY_ON_PUSH` mounting `ui_dom_node *` + WASM `window.history` hooks |
| **Forms (`cfc_cva_t`)** | Two-way adapters for `cmn_textbox_t`, `cmn_checkbox_t`, `cmn_slider_t` | Two-way adapters for `ui_input_base`, `ui_checkbox_base`, `ui_select_base` |
| **Paging (`cfc_data_source_t`)** | Drives `cmn_tableview_t` and `cmn_listbox_t` virtual rows | Drives `ui_datagrid_base`, `ui_table_base`, and `ui_virtual_scroll_base` |
| **RTL & I18n (`cfc_i18n_t`)** | Reactively flips `cmn_flex_t` direction and `cfc_predictive_back_set_rtl` | Reactively updates CSS `direction: rtl` computed style root and `cfc_predictive_back_set_rtl` |
