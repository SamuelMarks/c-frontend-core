# c-frontend-core (`cfc`)

![Test Coverage](https://img.shields.io/badge/Test_Coverage-100.0%25-brightgreen) ![Doc Coverage](https://img.shields.io/badge/Doc_Coverage-100.0%25-brightgreen)
[![CI](https://github.com/SamuelMarks/c-frontend-core/actions/workflows/ci.yml/badge.svg)](https://github.com/SamuelMarks/c-frontend-core/actions/workflows/ci.yml)
![Standard](https://img.shields.io/badge/C_Standard-ISO_C90_(ANSI_C89)-blue)
![License](https://img.shields.io/badge/License-Apache--2.0_OR_MIT-blue)

`c-frontend-core` (`cfc`) is a **strict ISO C90 (ANSI C89), zero-rendering, view-agnostic headless frontend architecture library**. It provides a complete, deterministic client application runtime—reactive fine-grained signals, deep-link routing, predictive-back gesture physics, Android Room-inspired local persistence and offline-first REST/OAuth2/SSE/WebSocket synchronization, SQL-injection-safe reactive pagination, headless reactive forms and multi-step wizards, authenticated encrypted preferences, and BCP-47 internationalization—with **zero dependency on any pixel renderer, widget toolkit, DOM tree, or OS windowing loop**.

Originally engineered as the shared state, data, navigation, and business-logic foundation unifying **`c-multiplatform-native`** (retained-mode native OS widgets across Win32, Cocoa/AppKit, UIKit, GTK/Wayland, and Android NDK) and **`c-multiplatform`** (immediate-mode / W3C CSS custom GPU & software renderer), `c-frontend-core` is equally suited for standalone native desktop/mobile applications, embedded HMIs, terminal UIs, game UIs, WebAssembly (`Emscripten`) single-page applications, and headless C/C++ client SDKs.

---

## Documentation Map

| Document | Scope & Audience |
| :--- | :--- |
| **[README.md](README.md)** | Project overview, core engineering guarantees, subsystem matrix, quick start, CMake build configuration, upstream ecosystem integration, and multi-platform toolchain instructions. |
| **[ARCHITECTURE.md](ARCHITECTURE.md)** | Deep internal design reference: strict C89 portability mechanics, error percolation & AST verification invariants, glitch-free topological DAG propagation, lock-drop concurrency protocols, nested SQLite savepoint invalidation bitsets, offline outbox state machines, `cdd-c` JSON hydration pipelines, and cryptographic storage internals. |
| **[USAGE.md](USAGE.md)** | Practical developer handbook: copy-pasteable strict C89 recipes for every subsystem, custom allocator/arena/UI-dispatcher wiring, CVA widget binding, OAuth2 offline-first sync, custom conflict resolvers, multi-step wizards, WASM persistence, testing idioms, and an error-code troubleshooting guide. |

---

## Table of Contents

1. [Design Pillars & Non-Negotiable Guarantees](#design-pillars--non-negotiable-guarantees)
2. [Architectural Overview](#architectural-overview)
3. [Subsystem & Public Header Matrix](#subsystem--public-header-matrix)
4. [Feature Highlights by Subsystem](#feature-highlights-by-subsystem)
5. [Quick Start](#quick-start)
6. [CMake Integration & Packaging](#cmake-integration--packaging)
7. [CMake Options & Modular Compilation Matrix](#cmake-options--modular-compilation-matrix)
8. [Upstream Ecosystem Dependencies](#upstream-ecosystem-dependencies)
9. [Compilers, Platforms & Verification Workflows](#compilers-platforms--verification-workflows)
10. [Repository Layout](#repository-layout)
11. [License](#license)

---

## Design Pillars & Non-Negotiable Guarantees

- **Strict ISO C90 (ANSI C89) Portability**:
  - Compiles cleanly with `-std=c89` / `-ansi -pedantic` (`CMAKE_C_STANDARD 90`, `CMAKE_C_EXTENSIONS OFF` on native targets).
  - Zero `//` comments, zero mixed declarations and statements (`-Wdeclaration-after-statement`), zero anonymous unions, zero variable-length arrays, and full fixed-width integer compatibility back to **MSVC 2005 (`_MSC_VER < 1600`)** through **MSVC 2026**, **GCC**, **Clang / AppleClang**, **MinGW**, **Cygwin**, and **Emscripten (WebAssembly)**.
  - **Zero `<windows.h>` inclusion** anywhere in `include/` or `src/` to eliminate namespace pollution and binary compile-time bloat on Windows.
  - Native **MSVC Safe CRT** intrinsics (`memcpy_s`, `strcpy_s`, `strncpy_s`, `strcat_s`, `_snprintf_s`) when compiled under `_MSC_VER`—requiring **zero `_CRT_SECURE_NO_WARNINGS`**—paired with deterministic bounds-checked C89 fallbacks on POSIX/GNU toolchains.

- **Maximum Compiler Warning Strictness**:
  - **GCC / Clang / MinGW / Cygwin**: `-ansi -pedantic -Wall -Wextra -Werror -Wformat=2 -Wshadow -Wwrite-strings -Wstrict-prototypes -Wmissing-prototypes -Wold-style-definition -Wredundant-decls -Wnested-externs -Wdeclaration-after-statement`.
  - **MSVC (2005–2026 & Wine)**: `/W4 /WX` plus optional Debug runtime checks (`/RTC1`, `/RTCs`, `/RTCu`).
  - Enforced with **zero `-Wno-*` flags**, **zero `/wd*` flags**, and **zero `#pragma` warning suppressions**.

- **Single Unified Error Enum & 100% AST-Verified Error Percolation**:
  - Every fallible or non-void public function, internal helper, and callback virtual-method-table (`vtable`) pointer returns a single unified [`cfc_error_e`](include/cfc/error.h) (`CFC_OK = 0` .. `CFC_ERR_UNSUPPORTED = 20`) and writes outputs via explicit `T *out_*` parameters.
  - Every function and callback typedef is annotated with `CFC_NO_DISCARD` / `CFC_NO_DISCARD_FN_PTR` (`[[nodiscard]]` on C23/C++17, `__attribute__((warn_unused_result))` on GCC/Clang, `_Check_return_` SAL on MSVC).
  - Enforced in CI by `libclang` AST analyzers from [`SamuelMarks/c-ci`](https://github.com/SamuelMarks/c-ci): `check_enum_returns_clang.py`, `check_no_discard_void_clang.py` (forbidding `(void)fn(...)` discards across `src/` and `tests/`), and `check_error_percolation_clang.py`.

- **Zero-Rendering Inversion of Control**:
  - `cfc` makes zero assumptions about how views are rendered or how threads are scheduled. Host toolkits inject thin C89 vtables for memory allocation ([`cfc_allocator_t`](include/cfc/memory.h) or [`cfc_arena_t`](include/cfc/arena.h)), UI event-loop marshaling ([`cfc_ui_dispatcher_t`](include/cfc/sync.h)), screen lifecycle mounting ([`cfc_view_ops_t`](include/cfc/router.h)), two-way input widget binding ([`cfc_cva_t`](include/cfc/cva.h)), and browser history/storage bridges ([`cfc_router_history_bridge_t`](include/cfc/router.h), [`cfc_wasm_storage_vtable_t`](include/cfc/preferences.h)).

- **100.0% Test Coverage & 100.0% Documentation Coverage**:
  - Verified at **100.0% line, 100.0% function, and 100.0% branch coverage** via `gcovr` over an exhaustive `greatest.h` test suite utilizing deterministic OOM countdown injection (`cfc_mock_alloc_set`), mutex operation fault injection (`cfc_mock_mutex_fail_set`), mock `c-orm` driver vtables, and mock `c-abstract-http` transports.
  - Verified at **100.0% Doxygen XML symbol coverage** across both public headers (`include/cfc/*.h`) and internal headers/sources (`src/*.h`, `src/*.c`) with `WARN_AS_ERROR = YES`.

---

## Architectural Overview

```mermaid
flowchart TD
    subgraph Renderers["Downstream UI Renderers & Host Applications"]
        CMN["c-multiplatform-native (Win32 / Cocoa / UIKit / GTK / Android)"]
        CMP["c-multiplatform (Immediate-Mode / W3C CSS Renderer)"]
        APP["Standalone C / C++ / Embedded / Emscripten WASM Apps"]
    end

    subgraph Bridges["Toolkit-Agnostic Inversion-of-Control VTables"]
        VOPS["cfc_view_ops_t & cfc_cva_t"]
        DISP["cfc_ui_dispatcher_t & cfc_allocator_t"]
        WASM["History & Web Storage Bridges"]
    end

    subgraph Core["c-frontend-core (cfc) Headless Subsystems"]
        SIG["Signals DAG, Computed, Effects & State Registry"]
        RTR["Deep-Link Router, Route Guards & Predictive Back"]
        FRM["Reactive Forms, Validators, Debounce & Wizards"]
        DS["Reactive DataSource & SQL-Safe Room Paging"]
        ROOM["Room DB, Savepoints, InvalidationTracker & Live DAOs"]
        SYNC["Offline-First Sync (REST / OAuth2 / Conflicts / SSE / WS)"]
        PREF["Typed Preferences & ChaCha20-HMAC-SHA256 Secret Store"]
        I18N["Headless I18n, BCP-47 RTL, CLDR Plurals & Formatters"]
        FND["Foundation: cfc_error_e, Arena, Safe Strings, Mutex"]
    end

    subgraph Deps["Upstream Strict-C89 Ecosystem"]
        CORM["c-orm (SQLite / Postgres / MySQL / Migrations / OAuth2)"]
        CAH["c-abstract-http (HTTP / SSE / WebSockets / ThreadPool)"]
        CDDC["cdd-c (JSON DOM / Struct Reflection / Codecs)"]
        CFS["c-fs & c89stringutils"]
    end

    CMN --> Bridges
    CMP --> Bridges
    APP --> Bridges
    Bridges --> Core

    RTR --> SIG
    FRM --> SIG
    DS --> SIG
    DS --> ROOM
    SYNC --> ROOM
    ROOM --> SIG
    PREF --> SIG
    PREF --> ROOM
    I18N --> SIG

    SIG --> FND
    RTR --> FND
    FRM --> FND
    ROOM --> FND
    PREF --> FND
    I18N --> FND

    ROOM --> CORM
    SYNC --> CAH
    SYNC --> CDDC
    PREF --> CFS
    PREF --> CDDC
    I18N --> CDDC
    I18N --> CFS
    FND --> CAH
    FND --> CFS
```

---

## Subsystem & Public Header Matrix

Include [`#include "cfc/cfc.h"`](include/cfc/cfc.h) for the full umbrella API (automatically respecting `CFC_NO_*` modular build flags), or include individual subsystem headers directly:

| Subsystem | Public Headers (`include/cfc/`) | Primary Opaque Handles | CMake Toggle (`ON` default) | Guard Macro When `OFF` |
| :--- | :--- | :--- | :--- | :--- |
| **Umbrella & ABI** | [`cfc.h`](include/cfc/cfc.h), [`export.h`](include/cfc/export.h), [`types.h`](include/cfc/types.h) | — | Always enabled | — |
| **Core Foundation** | [`error.h`](include/cfc/error.h), [`memory.h`](include/cfc/memory.h), [`arena.h`](include/cfc/arena.h), [`string_safe.h`](include/cfc/string_safe.h), [`sync.h`](include/cfc/sync.h) | `cfc_arena_t`, `cfc_mutex_t` | Always enabled | `CFC_SINGLE_THREADED` (when single-threaded) |
| **Reactive Signals & State** | [`signals.h`](include/cfc/signals.h), [`state_registry.h`](include/cfc/state_registry.h) | `cfc_signal_graph_t`, `cfc_signal_t`, `cfc_computed_t`, `cfc_effect_t`, `cfc_state_registry_t` | `CFC_ENABLE_SIGNALS` | `CFC_NO_SIGNALS` |
| **Navigation & Gestures** | [`router.h`](include/cfc/router.h), [`predictive_back.h`](include/cfc/predictive_back.h) | `cfc_router_t`, `cfc_route_request_t`, `cfc_predictive_back_t` | `CFC_ENABLE_ROUTER` | `CFC_NO_ROUTER` |
| **Room Persistence & Sync** | [`room_db.h`](include/cfc/room_db.h), [`room_invalidation.h`](include/cfc/room_invalidation.h), [`room_dao.h`](include/cfc/room_dao.h), [`room_sync.h`](include/cfc/room_sync.h) | `cfc_room_db_t`, `cfc_room_invalidation_t`, `cfc_room_dao_t`, `cfc_room_sync_t` | `CFC_ENABLE_ROOM` | `CFC_NO_ROOM` |
| **DataSources & Paging** | [`data_source.h`](include/cfc/data_source.h), [`room_paging.h`](include/cfc/room_paging.h) | `cfc_data_source_t`, `cfc_room_paging_t` | `CFC_ENABLE_DATA_SOURCE` | `CFC_NO_DATA_SOURCE` |
| **Reactive Forms & Wizards** | [`cva.h`](include/cfc/cva.h), [`form_validators.h`](include/cfc/form_validators.h), [`form_control.h`](include/cfc/form_control.h), [`form_group.h`](include/cfc/form_group.h), [`form_array.h`](include/cfc/form_array.h), [`form_wizard.h`](include/cfc/form_wizard.h) | `cfc_form_control_t`, `cfc_form_group_t`, `cfc_form_array_t`, `cfc_wizard_t` | `CFC_ENABLE_FORMS` | `CFC_NO_FORMS` |
| **Preferences & Secrets** | [`preferences.h`](include/cfc/preferences.h) | `cfc_preferences_t` | `CFC_ENABLE_PREFERENCES` | `CFC_NO_PREFERENCES` |
| **Internationalization** | [`i18n.h`](include/cfc/i18n.h) | `cfc_i18n_t` | `CFC_ENABLE_I18N` | `CFC_NO_I18N` |

---

## Feature Highlights by Subsystem

### 1. Core Foundation (`error`, `memory`, `arena`, `string_safe`, `sync`)
- **Unified Error Domain**: 21 semantic error codes (`CFC_OK` through `CFC_ERR_UNSUPPORTED`), `cfc_error_string()`, and lossless upstream error translators (`cfc_error_from_orm`, `cfc_error_from_http`, `cfc_error_from_cfs`).
- **Injectable Allocators**: Process-wide default or per-instance [`cfc_allocator_t`](include/cfc/memory.h) vtables, overflow-checked `cfc_alloc_calloc()`, and dangling-pointer-safe `cfc_free(&ptr)` (nullifying `*ptr = NULL`).
- **Hierarchical Bump Arenas**: Power-of-two aligned bump allocation ([`cfc_arena_t`](include/cfc/arena.h)), dedicated oversized block handling, O(1) nested cursor savepoints (`cfc_arena_save` / `cfc_arena_restore`), block-retaining `cfc_arena_reset`, and `cfc_arena_as_allocator()` adapting any arena into a standard `cfc_allocator_t`.
- **Bounds-Checked Strings**: `cfc_memcpy_s`, `cfc_strcpy_s`, `cfc_strncpy_s`, `cfc_strcat_s`, `cfc_strlen_s`, `cfc_sprintf_s` (rejecting silent truncation with `CFC_ERR_OVERFLOW`), `cfc_strdup`, and `cfc_strndup`.
- **Concurrency & UI Dispatch**: Cross-platform `cfc_mutex_t` (wrapping `AbstractHttpMutex` or compiling to zero-cost no-ops under `CFC_SINGLE_THREADED`) and `cfc_ui_dispatcher_t` for marshaling background DB/HTTP/async-validation completions onto host UI threads.

### 2. Reactive Signals DAG & Application State Registry (`signals`, `state_registry`)
- **Glitch-Free Topological Propagation**: Post-order DFS topological sort guarantees that diamond dependency graphs (`A -> B`, `A -> C`, `{B, C} -> D`) evaluate `D` **exactly once** per mutation without transient intermediate states, and detect cycles deterministically (`CFC_ERR_CYCLE`).
- **Dynamic Dependency Tracking**: `cfc_computed_t` and `cfc_effect_t` automatically clear and re-record upstream dependencies on each run, seamlessly adapting to conditional branches (`flag ? sig_a : sig_b`).
- **Tagged-Union Payloads & Ergonomic Typed Helpers**: First-class `INT32`, `INT64`, `FLOAT32`, `FLOAT64`, `BOOL`, deep-copied owned `STRING`, and custom-destructed `POINTER` payloads with custom `cfc_equality_fn` and `cfc_destructor_fn` hooks.
- **Scoped Isolation, Batching & State Sharing**: Isolated `cfc_signal_graph_t` contexts (alongside a lazy thread-safe global default graph), nested coalescing `cfc_signal_batch_begin`/`end` transactions, `cfc_signal_peek` / `untracked` scopes, effect cleanup disposers (`on_cleanup_fn`), and string-keyed `cfc_state_registry_t` lookup.

### 3. View-Agnostic Router, HTML5 History & Predictive Back (`router`, `predictive_back`)
- **Toolkit-Decoupled Screen Lifecycles**: `cfc_view_ops_t` (`mount_fn`, `unmount_fn`, `destroy_fn`) supports both `CFC_STACK_DESTROY_ON_PUSH` (memory-frugal mobile/native navigation) and `CFC_STACK_KEEP_ALIVE_ON_PUSH` (cached DOM/view-tree retention), plus headless `NULL`-view routing.
- **Deep-Link & RFC 3986 URI Engine**: Handles `myapp://host/users/42?tab=bio#sec` and `myapp://login`, static segments, `:named` parameters, `*wildcard` catch-all tails, query strings (`+`-as-space), fragments, and strict `%XX` validation (rejecting malformed hex and embedded `%00`).
- **Guards, Forward History & Reactive Signals**: `can_activate` and `can_deactivate` guards supporting `ALLOW`, `BLOCK` (`CFC_ERR_GUARD_BLOCKED`), and bounded `REDIRECT` (`CFC_ERR_REDIRECT_LOOP` protection); full `back`/`forward` stack retention; reactive `path_signal`, `can_go_back_signal`, and `can_go_forward_signal`.
- **Emscripten HTML5 History & Predictive Back**: JS-injection-safe `window.history.pushState` / `replaceState` + `popstate` synchronization (`cfc_router_install_platform_hooks`), paired with an LTR/RTL-aware edge-swipe state machine (`cfc_predictive_back_t`) driving `[0.0, 1.0]` transition progress signals and automatic `cfc_router_back` commits.

### 4. Room Database, Savepoint InvalidationTracker, Typed DAOs & Offline-First Sync (`room_*`)
- **Database Builder & Migrations**: Opens SQLite (`:memory:` or disk with `WAL` and `foreign_keys`) or wraps existing `c_orm_db_t` connections (PostgreSQL, MySQL, mock drivers); executes versioned `c_orm_migration_t` arrays or migration directories with optional `fallback_to_destructive_migration`; exports/imports portable snapshots (`VACUUM INTO` / WASM IDBFS & OPFS).
- **Savepoint-Aware `InvalidationTracker`**: Dynamic >64-table bitset stack tracks dirty tables across arbitrarily nested transactions (`BEGIN` at depth 1, SQL `SAVEPOINT` at depth > 1)—discarding invalidated bits on inner/outer rollback and coalescing notifications + monotonic `INT64` table version signals into a **single flush** on outermost commit.
- **Metadata-Driven DAOs & Live Queries**: Single & batch `insert`, `upsert`, `update`, `update_partial`, `update_optimistic` (version-checked `CFC_ERR_CONFLICT`), `delete`, `find_*`, `select_raw`, `exists`, `count`, plus Android `LiveData`/`Flow`-style `cfc_room_dao_observe_by_id_int32` and `cfc_room_dao_observe_all` signals.
- **Offline-First Sync Engine (`NetworkBoundResource`)**: Non-intrusive `_cfc_room_sync_outbox` and `_cfc_room_sync_cursor` SQLite metadata tables with offline mutation coalescing (`CREATE+UPDATE -> CREATED`, `CREATE+DELETE -> immediate purge`, `CLEAN+DELETE -> tombstone`), 3-tier `cdd-c` C `struct` <-> JSON codecs & RFC 7396 Merge Patch, pre-flight & HTTP `401` OAuth2 token refresh, `ETag` / `If-Match` / `304 Not Modified` delta cursors, 4 conflict policies (`SERVER_WINS`, `CLIENT_WINS`, `LAST_WRITE_WINS`, `CUSTOM`), cooperative `CmpProgressBinding` cancellation, reactive sync telemetry signals, and `c-abstract-http` SSE & WebSocket real-time delta/invalidation adapters.

### 5. Reactive DataSources & SQL-Injection-Safe Room Paging (`data_source`, `room_paging`)
- **Unified Grid & Virtual-Scroll Model**: `cfc_data_source_t` manages `(offset, limit, total_items, loaded_items, is_loading, last_error)` state, rollback-safe multi-column sort and filter descriptors, and reactive `state_signal` / `data_signal` streams.
- **Zero-SQL-Injection Room Paging Bridge**: `cfc_room_paging_t` validates every sort and filter `column_id` strictly against `c_orm_table_meta_t` column whitelists, compiles parameterized `WHERE` / `LIKE` / `ORDER BY` / `LIMIT` / `OFFSET` + `COUNT(*)` queries via `c_orm_query_builder.h`, and automatically reloads the active page whenever `InvalidationTracker` commits table mutations.

### 6. Headless Reactive Forms, ControlValueAccessor (CVA) & Wizards (`cva`, `form_*`)
- **Two-Way Widget Binding without Loops**: `cfc_cva_t` binds any native or custom input control to a `cfc_form_control_t` with re-entrancy protection, blur/touch tracking, and automatic disabled-state propagation.
- **Rich Validators, Debounce & Ticketed Async Checks**: Built-in `required`, `min_length`, `max_length`, `range_int32`, `range_float64`, `email`, zero-dependency C89 regex-subset `pattern`, and `c-orm` column/struct schema validators (`cfc_validator_orm_column`, `cfc_form_group_validate_orm_meta`); OS-timer-free `cfc_form_control_tick` keystroke debouncing; monotonic `uint64_t` async validation tickets discarding stale out-of-order completions.
- **Hierarchical Containers & Multi-Step Wizards**: Cycle-checked `cfc_form_group_t` and `cfc_form_array_t` status aggregation (`VALID`, `INVALID`, `PENDING`, `DISABLED`) feeding `cfc_wizard_t` step controllers that gate forward transitions on form validity and expose `current_index_signal`, `can_next_signal`, `can_prev_signal`, and `is_complete_signal`.

### 7. Cross-Platform Preferences & Encrypted Secret Store (`preferences`)
- **Four Pluggable Storage Backends**: `CFC_PREFS_BACKEND_MEMORY`, `CFC_PREFS_BACKEND_ROOM_SQLITE` (`_cfc_preferences` table), `CFC_PREFS_BACKEND_CFS_JSON` (crash-safe temp-write-and-rename via `c-fs` + `cdd-c`), and `CFC_PREFS_BACKEND_WASM_STORAGE` (`localStorage` via `EM_JS` or custom `cfc_wasm_storage_vtable_t`).
- **Live Key Observation & Authenticated Crypto**: Typed getters/setters (`string`, `int32`, `int64`, `float64`, `bool`, `binary`), live `cfc_preferences_observe_key` signals, `ChaCha20-HMAC-SHA256` Encrypt-then-MAC (`cfc_preferences_set_secret` / `get_secret`, rejecting tampered ciphertexts with `CFC_ERR_CRYPTO`), automatic `0600` owner-only file permissions, and LTO-barrier `cfc_secure_zero()`.

### 8. Headless Internationalization & Locale-Aware Formatters (`i18n`)
- **Zero-`setlocale` Thread-Safe I18n**: Flat and arbitrarily nested JSON catalog loading (`cdd-c` + `c-fs`), 4-tier BCP-47 fallback chains (`fr-CA` -> `fr` -> `en-US` -> `en`), script & language RTL detection (`-Arab`, `-Hebr`, `ar`, `he`, `fa`, `ur`, etc.), and reactive `locale_signal` / `rtl_signal` streams.
- **CLDR Pluralization, Interpolation & Year-2038-Proof Formatters**: 6-category CLDR plural rules (`zero`, `one`, `two`, `few`, `many`, `other`) across Western, Slavic, and Arabic language families; bounds-checked `{{key}}` template interpolation; locale-grouped number and ISO 4217 currency formatters (`USD`, `EUR`, `GBP`, `JPY`, etc.); and 64-bit millisecond UTC civil calendar date formatting immune to 32-bit `time_t` Year-2038 overflow.

---

## Quick Start

Below is a self-contained **strict ANSI C89** example demonstrating reactive signals, derived computed state, side-effects, headless routing, and assertive `cfc_error_e` percolation:

```c
/* clang-format off */
#include <stdio.h>
#include "cfc/cfc.h"
/* clang-format on */

typedef struct app_state {
  cfc_signal_t *cart_items;
  cfc_signal_t *unit_price;
} app_state_t;

static CFC_NO_DISCARD cfc_error_e compute_total_cb(void *userdata,
                                                   int32_t *out_total) {
  cfc_error_e rc;
  const app_state_t *st;
  int32_t items;
  int32_t price;

  st = (const app_state_t *)userdata;
  rc = cfc_signal_int32_get(st->cart_items, &items);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_get(st->unit_price, &price);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_total = items * price;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e log_total_effect_cb(void *userdata) {
  cfc_error_e rc;
  cfc_computed_t *total_comp;
  int32_t total;

  total_comp = (cfc_computed_t *)userdata;
  rc = cfc_computed_int32_get(total_comp, &total);
  if (rc != CFC_OK) {
    return rc;
  }
  printf("Cart total updated: %ld cents\n", CFC_CAST_INT32(total));
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e checkout_route_cb(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  cfc_error_e rc;
  const char *order_id;
  const char *promo;

  *out_view = userdata;
  *out_view = NULL;
  rc = cfc_route_request_get_param(req, "id", &order_id);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_route_request_get_query(req, "promo", &promo);
  if (rc != CFC_OK && rc != CFC_ERR_NOT_FOUND) {
    return rc;
  }
  printf("Routed to order #%s (promo=%s)\n", order_id,
         (promo != NULL) ? promo : "none");
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e run_demo(void) {
  cfc_error_e rc;
  app_state_t state;
  cfc_computed_t *total;
  cfc_effect_t *effect;
  cfc_router_t *router;

  state.cart_items = NULL;
  state.unit_price = NULL;
  total = NULL;
  effect = NULL;
  router = NULL;

  rc = cfc_signal_int32_create(2, &state.cart_items);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_create(1500, &state.unit_price);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_int32_create(compute_total_cb, &state, &total);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_effect_create(log_total_effect_cb, NULL, total, NULL, NULL, &effect);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Coalesce multiple signal updates into a single topological pass */
  rc = cfc_signal_batch_begin(NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_set(state.cart_items, 4);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_set(state.unit_price, 1250);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_batch_end(NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Headless deep-link routing */
  rc = cfc_router_create(NULL, NULL, &router);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_router_register(router, "/orders/:id", checkout_route_cb, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_router_handle_deep_link(
      router, "shopapp://checkout/orders/42?promo=SAVE20");
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_router_destroy(&router);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_effect_destroy(&effect);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_destroy(&total);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&state.unit_price);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&state.cart_items);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}

int main(void) {
  cfc_error_e rc;
  const char *err_str;

  rc = run_demo();
  if (rc != CFC_OK) {
    if (cfc_error_string(rc, &err_str) == CFC_OK) {
      fprintf(stderr, "Demo failed: %s (%d)\n", err_str, (int)rc);
    }
    return 1;
  }
  return 0;
}
```

For comprehensive tutorials on Room DAOs, offline-first OAuth2 sync, SQL-safe DataSource paging, reactive forms with CVA bindings, multi-step wizards, encrypted secrets, and I18n catalogs, see **[USAGE.md](USAGE.md)**.

---

## CMake Integration & Packaging

### Option A: `FetchContent_MakeAvailable` (Recommended)

`c-frontend-core` exposes both `c-frontend-core` and the namespaced alias target `cfc::cfc`. When cloned alongside sibling repositories (`../c-orm`, `../c-abstract-http`, `../cdd-c`, `../c-fs`, `../c89stringutils`, and transitive `../c-str-span`), `CMakeLists.txt` automatically discovers and reuses local checkouts before falling back to GitHub `master`.

```cmake
cmake_minimum_required(VERSION 3.15)
project(my_app LANGUAGES C)

include(FetchContent)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../c-frontend-core/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_C_FRONTEND_CORE
        "${CMAKE_CURRENT_SOURCE_DIR}/../c-frontend-core" CACHE PATH "" FORCE)
endif()

FetchContent_Declare(
    c_frontend_core
    GIT_REPOSITORY https://github.com/SamuelMarks/c-frontend-core.git
    GIT_TAG        master
)
FetchContent_MakeAvailable(c_frontend_core)

add_executable(my_app src/main.c)
target_link_libraries(my_app PRIVATE cfc::cfc)
```

### Option B: Installed CMake Config Package (`find_package`)

Enable `-DCFC_INSTALL=ON` to generate `GNUInstallDirs`-compliant headers, archives/DLLs, and `cfcConfig.cmake` / `cfcConfigVersion.cmake` exports:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCFC_INSTALL=ON -DBUILD_TESTING=OFF
cmake --build build --parallel
cmake --install build --prefix /usr/local
```

Downstream CMake projects can then consume the installed package directly:

```cmake
find_package(cfc 0.1 REQUIRED CONFIG)
target_link_libraries(my_app PRIVATE cfc::cfc)
```

---

## CMake Options & Modular Compilation Matrix

### Build Variant, Runtime, Sanitizer & Packaging Options

| CMake Option | Values / Default | Description |
| :--- | :--- | :--- |
| `BUILD_SHARED_LIBS` | `OFF` (default) / `ON` | Builds `c-frontend-core` as a shared library (`.dll` / `.dylib` / `.so`) with hidden default symbol visibility (`CFC_EXPORT`) instead of a static archive. |
| `CFC_CRT_LINKAGE` | `"Shared"` (default) / `"Static"` | Controls MSVC CRT linkage (`MultiThreaded[Debug]DLL` `/MD` vs `MultiThreaded[Debug]` `/MT`) and propagates the matching CRT setting across all enabled upstream dependencies (`c-orm`, `c-abstract-http`, `c-fs`, `cdd-c`, `c89stringutils`, `greatest`, and transitive `c-str-span`). Also honors `CDD_CRT_LINKAGE`. |
| `CFC_CHARSET` | `"UNICODE"` (default) / `"ANSI"` | Defines `UNICODE` and `_UNICODE` (or `_MBCS`) on Win32 builds. Also honors `CDD_CHARSET`. |
| `CFC_THREADING` | `"Multi-threaded"` (default) / `"Single-threaded"` | Links OS threads (`Threads::Threads`) when multi-threaded, or defines `CFC_SINGLE_THREADED=1` (compiling `cfc_mutex_t` to deterministic zero-cost no-ops and disabling upstream threading) when single-threaded. Also honors `CDD_THREADING`. |
| `CFC_LTO` | `OFF` (default) / `ON` | Enables Link-Time / Interprocedural Optimization (`CheckIPOSupported`) when supported by the active toolchain. |
| `CFC_MSVC_RTC` | `"OFF"` (default) / `"/RTC1"`, `"/RTCs"`, `"/RTCu"` | Enables MSVC Debug runtime stack-frame and uninitialized-variable checks (automatically disabling conflicting `/O*` and `/GL` flags). Also honors `CDD_MSVC_RTC`. |
| `CFC_ENABLE_COVERAGE` | `OFF` (default) / `ON` | Instruments `c-frontend-core` and test binaries with `--coverage -O0 -g` on GCC/Clang without polluting upstream subprojects. |
| `CFC_ENABLE_ASAN` | `OFF` (default) / `ON` | Enables AddressSanitizer (`-fsanitize=address -fno-omit-frame-pointer -g`) on GCC/Clang. |
| `CFC_ENABLE_UBSAN` | `OFF` (default) / `ON` | Enables UndefinedBehaviorSanitizer (`-fsanitize=undefined -fno-omit-frame-pointer -g`) on GCC/Clang. |
| `CFC_INSTALL` | `OFF` (default) / `ON` | Generates `install()` rules and `cfcConfig.cmake` package export files. |
| `BUILD_TESTING` | `ON` (top-level default) | Builds the 9 `greatest.h` test executables under `tests/` and defines `CFC_TESTING=1` (exposing deterministic OOM and mutex fault-injection seams). |

### Modular Subsystem Feature Toggles

Every high-level subsystem can be compiled out individually for ultra-minimal embedded or specialized builds:

| CMake Option | Default | Public Macro Defined When `OFF` | Behavior & Graceful Cross-Module Degradation When `OFF` |
| :--- | :---: | :--- | :--- |
| `CFC_ENABLE_SIGNALS` | `ON` | `CFC_NO_SIGNALS=1` | Excludes `signals.c` and `state_registry.c`. Router, Room, DataSource, Forms, Preferences, and I18n continue to function synchronously while their `*_get_*_signal` / `observe_*` endpoints cleanly return `CFC_ERR_UNSUPPORTED` (or omit signal-typed config fields where guarded). |
| `CFC_ENABLE_ROUTER` | `ON` | `CFC_NO_ROUTER=1` | Excludes `router_match.c`, `router_stack.c`, `router_wasm.c`, and `predictive_back.c`. |
| `CFC_ENABLE_ROOM` | `ON` | `CFC_NO_ROOM=1` | Skips fetching/linking `c-orm` and excludes `room_*.c`. `preferences_crypto.c` automatically switches to its built-in RFC 8439 `ChaCha20-HMAC-SHA256` implementation, and `CFC_PREFS_BACKEND_ROOM_SQLITE` returns `CFC_ERR_UNSUPPORTED`. |
| `CFC_ENABLE_DATA_SOURCE` | `ON` | `CFC_NO_DATA_SOURCE=1` | Excludes `data_source.c` and `room_paging.c`. |
| `CFC_ENABLE_FORMS` | `ON` | `CFC_NO_FORMS=1` | Excludes `form_validators.c`, `form_control.c`, `form_group.c`, and `form_wizard.c`. |
| `CFC_ENABLE_PREFERENCES` | `ON` | `CFC_NO_PREFERENCES=1` | Excludes `preferences.c` and `preferences_crypto.c`. |
| `CFC_ENABLE_I18N` | `ON` | `CFC_NO_I18N=1` | Excludes `i18n.c` and `i18n_format.c`. |

---

## Upstream Ecosystem Dependencies

All dependencies track `master` via CMake `FetchContent_MakeAvailable` (checking sibling `../${PROJECT_NAME}` checkouts first via `cfc_bind_local_dep` before falling back to GitHub, and only fetching dependencies required by the enabled subsystems):

| Dependency | Repository | Role in `c-frontend-core` |
| :--- | :--- | :--- |
| **`c-orm`** | [`SamuelMarks/c-orm`](https://github.com/SamuelMarks/c-orm) | SQLite / PostgreSQL / MySQL driver vtables, metadata-driven CRUD/batch/upsert, SQL savepoints, schema migrations, parameterized query builder (`room_paging`), `c_orm_validate` form schema checks, and `c_orm_oauth2` token parsing & `ChaCha20-HMAC-SHA256` encryption (only fetched when `CFC_ENABLE_ROOM=ON`). |
| **`c-abstract-http`** | [`SamuelMarks/c-abstract-http`](https://github.com/SamuelMarks/c-abstract-http) | Cross-platform `AbstractHttpMutex` synchronization (`cfc_mutex_t`), pluggable `HttpClient` REST transport, `CmpProgressBinding` cooperative cancellation, Server-Sent Events (`http_sse.h`), and WebSocket (`http_ws.h`) adapters. |
| **`cdd-c`** | [`SamuelMarks/cdd-c`](https://github.com/SamuelMarks/cdd-c) | Strict C89 JSON DOM (`c_cdd/json_dom.h`), runtime struct reflection (`c_cdd/reflect.h`), RFC 7396 JSON Merge Patch, and generated `<struct>_to_json` / `<struct>_from_json` codecs powering `room_sync`, `preferences` (`CFS_JSON` & `WASM_STORAGE`), and `i18n` catalog loading (only fetched when `CFC_ENABLE_ROOM`, `CFC_ENABLE_PREFERENCES`, or `CFC_ENABLE_I18N` is `ON`). |
| **`c-fs`** | [`SamuelMarks/c-fs`](https://github.com/SamuelMarks/c-fs) | Cross-platform UTF-8/wide-path filesystem operations, atomic temp-file renames, directory preparation for database snapshots, and `0600` owner-only secret store file permissions (`cfs_permissions`). |
| **`c89stringutils`** | [`offscale/c89stringutils`](https://github.com/offscale/c89stringutils) | Portable C89 safe string formatting and manipulation utilities (linked privately for `string_safe.c`). |
| **`c-ci`** | [`SamuelMarks/c-ci`](https://github.com/SamuelMarks/c-ci) | Cross-compiler CI matrix runners (Clang, GCC, MinGW, Cygwin, MSVC/Wine, Valgrind) and `libclang` AST pre-commit / CI static analysis gates. |
| **`greatest`** | [`SamuelMarks/greatest`](https://github.com/SamuelMarks/greatest) | Single-header C89 unit testing harness driving `tests/test_*.c` (only fetched when testing is enabled). |

---

## Compilers, Platforms & Verification Workflows

### Standard Native Build & Test (macOS / Linux / BSD / Windows)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### AddressSanitizer + UndefinedBehaviorSanitizer (Clang / GCC)

```sh
cmake -S . -B build_san \
  -DBUILD_TESTING=ON \
  -DCFC_ENABLE_ASAN=ON \
  -DCFC_ENABLE_UBSAN=ON
cmake --build build_san --parallel
ASAN_OPTIONS=allocator_may_return_null=1 ctest --test-dir build_san --output-on-failure
```

### Windows MSVC (Native Visual Studio or Cross-Compiled via Wine)

```powershell
cmake -S . -B build_msvc -DBUILD_TESTING=ON -DCFC_CRT_LINKAGE=Static -DCFC_MSVC_RTC=/RTC1
cmake --build build_msvc --config Debug --parallel
ctest --test-dir build_msvc -C Debug --output-on-failure
```

When running on macOS or Linux with [`c-ci`](https://github.com/SamuelMarks/c-ci) and Wine configured:

```sh
bash ~/repos/c-ci/build_msvc_wine.sh
```

### Emscripten / WebAssembly Build & Node.js Test Execution

```sh
emcmake cmake -S . -B build_wasm -DBUILD_TESTING=ON -DCFC_THREADING=Single-threaded
cmake --build build_wasm --parallel
ctest --test-dir build_wasm --output-on-failure
```

### 100.0% Test Coverage, 100.0% Doxygen Coverage & `libclang` AST Gates

```sh
# 1. Configure & build with compile_commands.json and gcov coverage instrumentation
cmake -S . -B build_coverage \
  -DBUILD_TESTING=ON \
  -DCFC_ENABLE_COVERAGE=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build_coverage --parallel
ctest --test-dir build_coverage --output-on-failure

# 2. Verify 100.0% line, function, branch (gcovr) and 100.0% Doxygen XML symbol coverage
python3 scripts/update_shields.py --build-dir build_coverage --check-100

# 3. Run strict LLVM clang-format check
find include src tests -name '*.h' -o -name '*.c' | xargs clang-format --dry-run --Werror --style=LLVM

# 4. Run c-ci libclang AST checks (enum returns, zero void-cast discards, strict error percolation)
python3 ../c-ci/precommit_hooks/check_enum_returns_clang.py -p build_coverage src include
python3 ../c-ci/precommit_hooks/check_no_discard_void_clang.py src tests --compile-args -Iinclude
python3 ../c-ci/precommit_hooks/check_error_percolation_clang.py src --compile-args -Iinclude
```

---

## Repository Layout

```text
c-frontend-core/
├── CMakeLists.txt                  # Top-level C90 build matrix, strict warning flags & FetchContent setup
├── README.md                       # Project overview, feature matrix, quick start & build guide
├── ARCHITECTURE.md                 # Deep internal architecture, data structures, algorithms & state machines
├── USAGE.md                        # Comprehensive C89 API recipes, integration patterns & troubleshooting
├── cmake/
│   ├── cfcConfig.cmake.in          # CMake package config template for find_package(cfc)
│   └── cfc_packaging.cmake         # GNUInstallDirs install & target export rules (CFC_INSTALL=ON)
├── docs/
│   └── Doxyfile                    # Strict Doxygen configuration (WARN_AS_ERROR = YES, XML + HTML)
├── include/cfc/
│   ├── cfc.h                       # Umbrella public header & semantic version macros
│   ├── export.h                    # CFC_EXPORT DLL/ELF visibility & CFC_PRINTF_ATTR macros
│   ├── types.h                     # C89 fixed-width integers, cfc_bool_e, format macros & opaque handles
│   ├── error.h                     # Unified cfc_error_e enum, CFC_NO_DISCARD & upstream error translators
│   ├── memory.h                    # Injectable cfc_allocator_t vtable, overflow-safe calloc & OOM seams
│   ├── arena.h                     # Hierarchical aligned bump arena, savepoints & vtable adapter
│   ├── string_safe.h               # Safe CRT / bounds-checked string & memory primitives
│   ├── sync.h                      # Cross-platform cfc_mutex_t, cfc_ui_dispatcher_t & mutex test seams
│   ├── signals.h                   # Reactive Signals DAG, Computed, Effects, Batching & Graph contexts
│   ├── state_registry.h            # String-keyed reactive signal sharing registry
│   ├── router.h                    # View-agnostic navigation stack, deep-link matcher, guards & WASM bridge
│   ├── predictive_back.h           # LTR/RTL edge-swipe predictive-back gesture state machine
│   ├── room_db.h                   # Room DB lifecycle, migrations, nested savepoints & file snapshots
│   ├── room_invalidation.h         # Dynamic-bitset table InvalidationTracker & version signals
│   ├── room_dao.h                  # Metadata-driven Room DAOs & live observed query signals
│   ├── room_sync.h                 # Offline-first sync engine, OAuth2 refresh, conflict policies & SSE/WS
│   ├── data_source.h               # Paginated, sorted & filtered reactive DataSource
│   ├── room_paging.h               # SQL-injection-safe Room DAO -> DataSource paging bridge
│   ├── cva.h                       # Widget-agnostic Control Value Accessor (cfc_cva_t) vtable
│   ├── form_validators.h           # Sync, async, built-in, C89 pattern/email & c-orm schema validators
│   ├── form_control.h              # Reactive FormControl, keystroke debounce, CVA bind & FormNode union
│   ├── form_group.h                # Hierarchical keyed FormGroup & c-orm entity validation
│   ├── form_array.h                # Dynamic indexed FormArray
│   ├── form_wizard.h               # Multi-step validated FormWizard controller
│   ├── preferences.h               # Multi-backend typed preferences & ChaCha20-HMAC-SHA256 secret store
│   └── i18n.h                      # Headless I18n catalogs, BCP-47 RTL, CLDR plurals & 64-bit formatters
├── scripts/
│   └── update_shields.py           # 100.0% gcovr line/func/branch & Doxygen XML coverage gate + badge updater
├── src/
│   ├── CMakeLists.txt              # Modular library target definition (c-frontend-core / cfc::cfc)
│   ├── error.c                     # Error strings, semantic version & c-orm/http/c-fs error translators
│   ├── memory.c                    # Default CRT allocator, custom vtable dispatch & OOM countdown mock
│   ├── arena.c                     # Aligned bump blocks, savepoints & slice-header realloc adapter
│   ├── string_safe.c               # MSVC Safe CRT / C89 bounded string implementations
│   ├── sync.c                      # AbstractHttpMutex wrapper, UI dispatcher & mutex fault injection
│   ├── signals_internal.h          # Shared reactive DAG node structures & internal engine declarations
│   ├── signals_graph.c             # Topological DFS DAG propagation, cycle detection, scopes & batching
│   ├── signals.c                   # Writable signals, typed wrappers, computed nodes & reactive effects
│   ├── state_registry.c            # Keyed signal registry & global singleton
│   ├── router_internal.h           # Shared router internal structures
│   ├── router_match.c              # RFC 3986 percent-decoder, deep-link normalizer & segment matcher
│   ├── router_stack.c              # Navigation history stack, view lifecycle ops & route guards
│   ├── router_wasm.c               # JS literal escaper & Emscripten HTML5 History popstate bridge
│   ├── predictive_back.c           # Edge-swipe progress normalization & commit threshold engine
│   ├── room_internal.h             # Shared Room DB, DAO, InvalidationTracker & Sync internal structures
│   ├── room_db.c                   # Database open/wrap, migrations, savepoint stack & snapshot I/O
│   ├── room_invalidation.c         # Dynamic uint64_t bitsets, tx-deferred dirty stack & version signals
│   ├── room_dao.c                  # c-orm CRUD wrappers, outbox hooks & live observed query signals
│   ├── room_sync_internal.h        # Shared Room Sync work-item, OAuth2 & outbox internal declarations
│   ├── room_sync_json.c            # cdd-c codec/reflection/c-orm struct <-> JSON & RFC 7396 Merge Patch
│   ├── room_sync_outbox.c          # SQLite outbox/cursor tables, mutation coalescing & DAO sync hooks
│   ├── room_sync_http.c            # Sync lifecycle, telemetry signals, HTTP transport & OAuth2 401 refresh
│   ├── room_sync.c                 # Conflict resolution policies, push/pull engines & entity hydration
│   ├── room_sync_realtime.c        # Real-time JSON delta handler & c-abstract-http SSE/WS callbacks
│   ├── data_source.c               # Abstract DataSource sort/filter descriptors & state/data signals
│   ├── room_paging.c               # Column whitelist validation & c_orm_query_builder live paging
│   ├── form_internal.h             # Shared FormControl, FormGroup & FormArray internal structures
│   ├── form_validators.c           # Built-in validators, C89 pattern engine & c-orm column checks
│   ├── form_control.c              # FormControl lifecycle, CVA loop guard, debounce tick & async tickets
│   ├── form_group.c                # FormGroup & FormArray hierarchy, cycle checks & status aggregation
│   ├── form_wizard.c               # Multi-step wizard page transitions & reactive navigation signals
│   ├── preferences_internal.h      # Shared preferences, backend persistence & secret internal structures
│   ├── preferences_backends.c      # Room SQLite, c-fs atomic 0600 JSON & WASM storage backends
│   ├── preferences.c               # In-memory KV store, lifecycle, typed accessors & observe_key signals
│   ├── preferences_crypto.c        # ChaCha20-HMAC-SHA256 secret encryption, 0600 perms & cfc_secure_zero
│   ├── i18n_internal.h             # Shared I18n catalog & BCP-47 internal structures
│   ├── i18n.c                      # Locale state, RTL subtag parser, JSON catalog flattening & lookup
│   └── i18n_format.c               # CLDR plurals, {{key}} interpolation & number/currency/64-bit date math
└── tests/
    ├── CMakeLists.txt              # Multi-file test executable matrix, greatest::greatest & OOM slot config
    ├── test_oom_common.h           # Shared greatest.h tracked OOM allocator bridges, enum str & DEFER hooks
    ├── test_oom_common.c           # Implementation of greatest.h OOM bridges for cfc, cdd-c & c-orm
    ├── test_foundation.c           # Error, allocator, arena, safe strings, sync & OOM/mutex fault tests
    ├── test_signals_common.h       # Shared diamond-DAG fixtures & failing allocator callbacks
    ├── test_signals.c              # Diamond DAG, dynamic deps, cycles, batching, threads & registry tests
    ├── test_signals_faults.c       # Signal/registry fault matrix, edge branches & re-entrancy regressions
    ├── test_router_common.h        # Shared fake view ops, history bridge recorders & route guards
    ├── test_router.c               # URI decoding, patterns, retention modes, guards, WASM & swipe tests
    ├── test_router_faults.c        # Router/predictive-back OOM, view-ops/mutex faults & rollback tests
    ├── test_room_core_common.h     # Shared Room entities, table metadata, observers & UI dispatchers
    ├── test_room_core.c            # Migrations, nested savepoints, invalidation, DAOs & live query tests
    ├── test_room_core_faults.c     # Mock ORM driver vtable, mutex faults, OOM sweeps & post-commit tests
    ├── test_room_sync_common.h     # Shared sync entities, mock clock, codecs, HTTP client & SQLite proxy
    ├── test_room_sync.c            # JSON codecs, cdd-c reflection, sync lifecycle & outbox coalescing
    ├── test_room_sync_protocol.c   # HTTP push/pull/304, OAuth2 401 refresh, conflicts & SSE/WS tests
    ├── test_room_sync_faults.c     # Deterministic OOM sweeps, mock ORM driver & SQLite proxy sweeps
    ├── test_room_sync_branches.c   # Exhaustive 100% branch verification & tx-rollback regressions
    ├── test_data_source_paging.c   # Sort/filter rollback, SQLi column rejection & live paging reload tests
    ├── test_forms_common.h         # Shared CVA widget fakes, async validator harness & ORM form metadata
    ├── test_forms.c                # Validators, CVA loop guard, debounce, async tickets & wizard tests
    ├── test_forms_faults.c         # Deterministic OOM sweeps, fault-callback branches & reset regressions
    ├── test_preferences_common.h   # Shared JSON allocator hooks & temp-file cleanup helpers
    ├── test_preferences.c          # All 4 backends, observe_key signals, encrypted secrets & MAC tests
    ├── test_preferences_faults.c   # Mock ORM SQLite driver faults & deterministic OOM sweeps
    └── test_i18n.c                 # Flat/nested catalogs, fallbacks, RTL, plurals & post-2038 date tests
```

---

## License

Dual-licensed under either of:

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))
- MIT License ([LICENSE-MIT](LICENSE-MIT))

at your option.
