# `c-frontend-core` (`cfc`) — Developer Usage Guide & Recipes

This handbook provides idiomatic, copy-pasteable **strict ISO C90 (ANSI C89)** recipes for integrating and using every subsystem in `c-frontend-core` (`cfc`).

For project build flags and dependencies, see **[README.md](README.md)**. For internal data structures, topological DAG mechanics, and state machines, see **[ARCHITECTURE.md](ARCHITECTURE.md)**.

---

## Table of Contents

1. [Headers, Linking & Coding Conventions](#1-headers-linking--coding-conventions)
2. [Foundation: Error Percolation, Allocators, Arenas, Safe Strings & Dispatchers](#2-foundation-error-percolation-allocators-arenas-safe-strings--dispatchers)
3. [Reactive Signals, Computed Values, Effects, Batching & State Registry](#3-reactive-signals-computed-values-effects-batching--state-registry)
4. [View-Agnostic Router, Deep Links, Guards, WASM History & Predictive Back](#4-view-agnostic-router-deep-links-guards-wasm-history--predictive-back)
5. [Room Database, Migrations, Nested Savepoints, DAOs & Live Queries](#5-room-database-migrations-nested-savepoints-daos--live-queries)
6. [Offline-First Sync (`NetworkBoundResource`), OAuth2, Conflicts & Real-Time SSE/WS](#6-offline-first-sync-networkboundresource-oauth2-conflicts--real-time-ssews)
7. [Reactive DataSources & SQL-Safe Room Paging](#7-reactive-datasources--sql-safe-room-paging)
8. [Headless Reactive Forms, ControlValueAccessor (CVA), Async Validation & Wizards](#8-headless-reactive-forms-controlvalueaccessor-cva-async-validation--wizards)
9. [Cross-Platform Preferences & Encrypted Secret Store](#9-cross-platform-preferences--encrypted-secret-store)
10. [Headless Internationalization (I18n), RTL Binding, Plurals & Formatters](#10-headless-internationalization-i18n-rtl-binding-plurals--formatters)
11. [Deterministic Unit Testing & Fault-Injection Idioms](#11-deterministic-unit-testing--fault-injection-idioms)
12. [Troubleshooting & Complete `cfc_error_e` Reference](#12-troubleshooting--complete-cfc_error_e-reference)

---

## 1. Headers, Linking & Coding Conventions

### 1.1 Umbrella vs. Granular Includes

Include [`cfc/cfc.h`](include/cfc/cfc.h) to pull in every enabled subsystem automatically:

```c
#include "cfc/cfc.h"
```

Or include only the specific subsystem headers your translation unit requires (e.g., `#include "cfc/signals.h"`, `#include "cfc/router.h"`, `#include "cfc/preferences.h"`).

> [!IMPORTANT]
> **Windows Shared Library (`.dll`) Consumers**: When linking against a CMake target (`cfc::cfc`), `CFC_BUILD_SHARED=1` is propagated automatically. If integrating manually without CMake against a DLL build of `c-frontend-core`, define `-DCFC_USE_SHARED=1` so `CFC_EXPORT` expands to `__declspec(dllimport)`.

### 1.2 The Three Golden Idioms of `cfc`

1. **Check Every `cfc_error_e` Return Value**: Every `cfc_*` function is marked `CFC_NO_DISCARD` (`warn_unused_result` / `_Check_return_`). Never cast a return value to `(void)`; store it in `cfc_error_e rc;` and percolate non-`CFC_OK` results immediately.
2. **Initialize Handles to `NULL` & Pass `&handle` to `*_destroy` / `*_close`**: All teardown routines (`cfc_signal_destroy(&sig)`, `cfc_router_destroy(&router)`, `cfc_room_db_close(&db)`, `cfc_free(&ptr)`) accept `NULL` inner pointers safely as no-ops and automatically reset `*handle = NULL`.
3. **Zero-Initialize Options & Union Payloads with `memset`**: Always zero config structs (`cfc_room_config_t`, `cfc_router_options_t`, `cfc_signal_payload_u`) via `memset(&cfg, 0, sizeof(cfg))` before populating fields so optional fields default cleanly across C89 and C++ callers.

---

## 2. Foundation: Error Percolation, Allocators, Arenas, Safe Strings & Dispatchers

### 2.1 Error Formatting & Upstream Error Translation

```c
/* clang-format off */
#include <stdio.h>
#include "cfc/error.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e log_and_translate_http(int http_driver_err,
                                                         int status_code) {
  cfc_error_e rc;
  cfc_error_e mapped;
  const char *msg;

  rc = cfc_error_from_http(http_driver_err, status_code, &mapped);
  if (rc != CFC_OK) {
    return rc;
  }
  if (mapped != CFC_OK) {
    rc = cfc_error_string(mapped, &msg);
    if (rc != CFC_OK) {
      return rc;
    }
    fprintf(stderr, "HTTP error mapped to cfc_error_e=%d (%s)\n", (int)mapped,
            msg);
  }
  return mapped;
}
```

### 2.2 Injecting a Custom Heap Allocator (`cfc_allocator_t`)

Host UI frameworks can route all `cfc` allocations through their own tracked heap or pool allocator globally (via `cfc_allocator_set_default`) or per subsystem (via `config.allocator`):

```c
/* clang-format off */
#include <stdlib.h>
#include "cfc/memory.h"
/* clang-format on */

typedef struct alloc_stats {
  size_t active_allocs;
} alloc_stats_t;

static CFC_NO_DISCARD cfc_error_e tracked_malloc_cb(void *ctx, size_t size,
                                                    void **out_ptr) {
  alloc_stats_t *st;
  void *p;

  st = (alloc_stats_t *)ctx;
  p = malloc(size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  st->active_allocs += 1u;
  *out_ptr = p;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e tracked_realloc_cb(void *ctx, void *ptr,
                                                     size_t new_size,
                                                     void **out_ptr) {
  alloc_stats_t *st;
  void *p;

  st = (alloc_stats_t *)ctx;
  p = realloc(ptr, new_size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  if (ptr == NULL) {
    st->active_allocs += 1u;
  }
  *out_ptr = p;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e tracked_free_cb(void *ctx, void *ptr) {
  alloc_stats_t *st;

  st = (alloc_stats_t *)ctx;
  if (ptr != NULL) {
    free(ptr);
    st->active_allocs -= 1u;
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e install_tracked_allocator(
    alloc_stats_t *stats) {
  cfc_allocator_t vtable;

  stats->active_allocs = 0u;
  vtable.ctx = stats;
  vtable.malloc_fn = tracked_malloc_cb;
  vtable.realloc_fn = tracked_realloc_cb;
  vtable.free_fn = tracked_free_cb;
  return cfc_allocator_set_default(&vtable);
}
```

### 2.3 Scoped Bump Arenas, Savepoints & `cfc_arena_as_allocator`

Use [`cfc_arena_t`](include/cfc/arena.h) for fast per-frame or per-request scratch memory, and adapt it into a `cfc_allocator_t` to run any `cfc` object with zero individual `free()` overhead:

```c
/* clang-format off */
#include "cfc/arena.h"
#include "cfc/string_safe.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e arena_savepoint_example(void) {
  cfc_error_e rc;
  cfc_arena_t *arena;
  cfc_allocator_t arena_alloc;
  cfc_arena_savepoint_t sp;
  void *header_buf;
  char *temp_label;

  arena = NULL;
  /* Create a 16 KiB block bump arena backed by the default allocator */
  rc = cfc_arena_create(NULL, 16384u, &arena);
  if (rc != CFC_OK) {
    return rc;
  }

  /* 16-byte aligned zeroed array allocation */
  rc = cfc_arena_calloc(arena, 64u, sizeof(double), 16u, &header_buf);
  if (rc != CFC_OK) {
    return cfc_arena_destroy(&arena);
  }

  /* Snapshot cursor before temporary scratch work */
  rc = cfc_arena_save(arena, &sp);
  if (rc != CFC_OK) {
    return cfc_arena_destroy(&arena);
  }

  /* Use the arena through the standard cfc_allocator_t vtable interface */
  rc = cfc_arena_as_allocator(arena, &arena_alloc);
  if (rc != CFC_OK) {
    return cfc_arena_destroy(&arena);
  }
  rc = cfc_strdup(&arena_alloc, "ephemeral-frame-string", &temp_label);
  if (rc != CFC_OK) {
    return cfc_arena_destroy(&arena);
  }

  /* Rewind temp_label in O(1) while keeping header_buf intact! */
  rc = cfc_arena_restore(arena, sp);
  if (rc != CFC_OK) {
    return cfc_arena_destroy(&arena);
  }

  return cfc_arena_destroy(&arena);
}
```

### 2.4 Bounds-Checked Strings & Portable 64-Bit Formatting

[`cfc/string_safe.h`](include/cfc/string_safe.h) rejects silent buffer truncation with `CFC_ERR_OVERFLOW`, while [`cfc/types.h`](include/cfc/types.h) provides MSVC/POSIX-portable format specifiers:

```c
/* clang-format off */
#include "cfc/string_safe.h"
#include "cfc/types.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e format_audit_line(int64_t user_id,
                                                    size_t byte_count,
                                                    char *out_buf,
                                                    size_t out_cap) {
  cfc_error_e rc;

  rc = cfc_sprintf_s(out_buf, out_cap,
                     "user=" CFC_INT64_FMT " bytes=" CFC_SIZE_FMT,
                     CFC_CAST_INT64(user_id), CFC_CAST_SIZE(byte_count));
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_strcat_s(out_buf, out_cap, " [OK]");
}
```

### 2.5 Binding a Host UI Event Loop (`cfc_ui_dispatcher_t`)

When background worker threads run HTTP sync or async form validation, inject a `cfc_ui_dispatcher_t` so reactive effects and table invalidations marshal onto your UI thread:

```c
/* clang-format off */
#include "cfc/sync.h"
/* clang-format on */

typedef struct my_ui_loop {
  int thread_id;
} my_ui_loop_t;

static CFC_NO_DISCARD cfc_error_e my_ui_post_cb(cfc_dispatch_task_fn task,
                                                void *task_arg, void *ui_ctx) {
  my_ui_loop_t *loop;

  loop = (my_ui_loop_t *)ui_ctx;
  if (loop != NULL && loop->thread_id < 0) {
    return CFC_ERR_INVAL;
  }
  /* In production: enqueue (task, task_arg) onto Win32 PostMessage,
   * Cocoa dispatch_async(dispatch_get_main_queue()), GTK g_idle_add, etc.
   * Here we execute synchronously for demonstration: */
  return task(task_arg);
}
```

---

## 3. Reactive Signals, Computed Values, Effects, Batching & State Registry

### 3.1 Typed Signals, Dynamic Conditional Computed Nodes & Effects with Cleanup

```c
/* clang-format off */
#include <stdio.h>
#include "cfc/signals.h"
/* clang-format on */

typedef struct temp_vm {
  cfc_signal_t *use_fahrenheit;
  cfc_signal_t *temp_c;
  cfc_signal_t *temp_f;
  cfc_computed_t *display_temp;
} temp_vm_t;

static CFC_NO_DISCARD cfc_error_e compute_display_temp_cb(void *userdata,
                                                          int32_t *out_val) {
  cfc_error_e rc;
  const temp_vm_t *vm;
  cfc_bool_e is_f;

  vm = (const temp_vm_t *)userdata;
  rc = cfc_signal_bool_get(vm->use_fahrenheit, &is_f);
  if (rc != CFC_OK) {
    return rc;
  }
  /* Dynamic branch tracking: only subscribes to the active unit's signal! */
  if (is_f == CFC_TRUE) {
    return cfc_signal_int32_get(vm->temp_f, out_val);
  }
  return cfc_signal_int32_get(vm->temp_c, out_val);
}

static CFC_NO_DISCARD cfc_error_e render_temp_effect_cb(void *userdata) {
  cfc_error_e rc;
  const temp_vm_t *vm;
  int32_t val;

  vm = (const temp_vm_t *)userdata;
  rc = cfc_computed_int32_get(vm->display_temp, &val);
  if (rc != CFC_OK) {
    return rc;
  }
  printf("Active temperature: %ld\n", CFC_CAST_INT32(val));
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e cleanup_temp_effect_cb(void *userdata) {
  /* Invoked prior to each effect re-run and on cfc_effect_destroy */
  return (userdata != NULL) ? CFC_OK : CFC_ERR_INVAL;
}

static CFC_NO_DISCARD cfc_error_e run_temperature_signals(void) {
  cfc_error_e rc;
  cfc_signal_graph_t *graph;
  temp_vm_t vm;
  cfc_effect_t *eff;

  /* Use an isolated graph so multiple windows or tests share zero global state */
  graph = NULL;
  rc = cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &graph);
  if (rc != CFC_OK) {
    return rc;
  }

  vm.use_fahrenheit = NULL;
  vm.temp_c = NULL;
  vm.temp_f = NULL;
  vm.display_temp = NULL;
  eff = NULL;

  rc = cfc_signal_bool_create(CFC_FALSE, &vm.use_fahrenheit);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_create(20, &vm.temp_c);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_int32_create(68, &vm.temp_f);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_int32_create(compute_display_temp_cb, &vm,
                                 &vm.display_temp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_effect_create(render_temp_effect_cb, cleanup_temp_effect_cb, &vm,
                         NULL, NULL, &eff);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Mutating temp_f while use_fahrenheit == CFC_FALSE does NOT fire eff! */
  rc = cfc_signal_int32_set(vm.temp_f, 72);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Switching use_fahrenheit dynamically rewires dependencies to temp_f */
  rc = cfc_signal_bool_set(vm.use_fahrenheit, CFC_TRUE);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Teardown in reverse order */
  rc = cfc_effect_destroy(&eff);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_computed_destroy(&vm.display_temp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&vm.temp_f);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&vm.temp_c);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&vm.use_fahrenheit);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_graph_destroy(&graph);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

### 3.2 Untracked Reads (`peek` / `untracked`) & Custom Pointer Payloads

- **Read without subscribing**: Use `cfc_signal_peek(sig, &payload)` (or wrap multiple typed reads inside `cfc_signal_untracked_begin(graph)` / `cfc_signal_untracked_end(graph)`) inside an `effect_fn` or `compute_fn` when you need a value for logging without creating a reactive dependency edge.
- **Owned custom structs in `CFC_SIGNAL_TYPE_POINTER`**: Supply `opts.equality_fn` and `opts.destructor_fn` to `cfc_signal_create` so replacing or destroying a pointer signal automatically frees old snapshots.

### 3.3 Keyed Cross-Component Sharing (`cfc_state_registry_t`)

```c
/* clang-format off */
#include "cfc/state_registry.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e state_registry_example(void) {
  cfc_error_e rc;
  cfc_state_registry_t *reg;
  cfc_signal_t *theme_sig;
  cfc_signal_payload_u val;

  reg = NULL;
  theme_sig = NULL;
  rc = cfc_state_registry_create(NULL, CFC_SYNC_MULTI_THREADED, &reg);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_string_create("dark", &theme_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_state_registry_register_signal(reg, "ui.theme", theme_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Any decoupled module can read or mutate by string key */
  memset(&val, 0, sizeof(val));
  val.str_val = (char *)"solarized";
  rc = cfc_state_registry_set_value(reg, "ui.theme", val);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Note: destroying the registry does NOT destroy registered signals */
  rc = cfc_state_registry_destroy(&reg);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&theme_sig);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

---

## 4. View-Agnostic Router, Deep Links, Guards, WASM History & Predictive Back

### 4.1 Mounting Views, Route Guards & Reactive Navigation Signals

```c
/* clang-format off */
#include <stdio.h>
#include <string.h>
#include "cfc/predictive_back.h"
#include "cfc/router.h"
#include "cfc/string_safe.h"
/* clang-format on */

typedef struct demo_screen {
  char title[64];
} demo_screen_t;

static CFC_NO_DISCARD cfc_error_e mount_screen_cb(void *host_container,
                                                  void *view,
                                                  void *adapter_ctx) {
  const demo_screen_t *scr;
  scr = (const demo_screen_t *)view;
  if (scr != NULL && host_container == adapter_ctx) {
    printf("[ViewOps] Mounted: %s\n", scr->title);
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e unmount_screen_cb(void *host_container,
                                                    void *view,
                                                    void *adapter_ctx) {
  const demo_screen_t *scr;
  scr = (const demo_screen_t *)view;
  if (scr != NULL && host_container == adapter_ctx) {
    printf("[ViewOps] Unmounted: %s\n", scr->title);
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e destroy_screen_cb(void *view,
                                                    void *adapter_ctx) {
  return (adapter_ctx == view) ? cfc_free_ptr(view) : cfc_free_ptr(view);
}

static CFC_NO_DISCARD cfc_error_e make_screen(const char *label,
                                              void **out_view) {
  cfc_error_e rc;
  void *raw;
  demo_screen_t *scr;

  rc = cfc_malloc(sizeof(demo_screen_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  scr = (demo_screen_t *)raw;
  rc = cfc_strcpy_s(scr->title, sizeof(scr->title), label);
  if (rc != CFC_OK) {
    return cfc_free_ptr(scr);
  }
  *out_view = scr;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e login_factory_cb(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  if (req == NULL && userdata != NULL) {
    return CFC_ERR_INVAL;
  }
  return make_screen("Login Screen", out_view);
}

static CFC_NO_DISCARD cfc_error_e profile_factory_cb(
    const cfc_route_request_t *req, void *userdata, void **out_view) {
  cfc_error_e rc;
  const char *user_id;
  char buf[64];

  if (userdata != NULL && req == NULL) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_route_request_get_param(req, "id", &user_id);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_sprintf_s(buf, sizeof(buf), "Profile #%s", user_id);
  if (rc != CFC_OK) {
    return rc;
  }
  return make_screen(buf, out_view);
}

/* Authentication guard redirecting unauthenticated /users/:id visits to /login */
static CFC_NO_DISCARD cfc_error_e auth_guard_cb(const char *from_path,
                                                const char *to_path,
                                                void *userdata,
                                                cfc_guard_action_e *out_action,
                                                char *redirect_buf,
                                                size_t redirect_buf_cap) {
  const cfc_bool_e *is_logged_in;
  is_logged_in = (const cfc_bool_e *)userdata;
  if (from_path != NULL && strncmp(to_path, "/users/", 7u) == 0 &&
      *is_logged_in == CFC_FALSE) {
    *out_action = CFC_GUARD_REDIRECT;
    return cfc_strcpy_s(redirect_buf, redirect_buf_cap, "/login");
  }
  *out_action = CFC_GUARD_ALLOW;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e router_and_swipe_example(void) {
  cfc_error_e rc;
  cfc_view_ops_t vops;
  cfc_router_options_t ropts;
  cfc_router_t *router;
  cfc_predictive_back_config_t pb_cfg;
  cfc_predictive_back_t *swipe;
  cfc_signal_t *progress_sig;
  cfc_bool_e logged_in;
  cfc_bool_e committed;

  memset(&vops, 0, sizeof(vops));
  vops.mount_fn = mount_screen_cb;
  vops.unmount_fn = unmount_screen_cb;
  vops.destroy_fn = destroy_screen_cb;

  memset(&ropts, 0, sizeof(ropts));
  ropts.retention = CFC_STACK_DESTROY_ON_PUSH;

  router = NULL;
  rc = cfc_router_create(&vops, &ropts, &router);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Synchronize with browser window.history on Emscripten (no-op on native) */
  rc = cfc_router_install_platform_hooks(router);
  if (rc != CFC_OK) {
    return rc;
  }

  logged_in = CFC_FALSE;
  rc = cfc_router_register(router, "/login", login_factory_cb, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_router_register(router, "/users/:id", profile_factory_cb, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_router_add_can_activate_guard(router, auth_guard_cb, &logged_in);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Unauthenticated visit redirects automatically to /login */
  rc = cfc_router_navigate(router, "/users/99");
  if (rc != CFC_OK) {
    return rc;
  }

  /* Log in and push /users/99 onto the stack (depth is now 2) */
  logged_in = CFC_TRUE;
  rc = cfc_router_navigate(router, "/users/99");
  if (rc != CFC_OK) {
    return rc;
  }

  /* Bind predictive-back gesture physics to drive cfc_router_back */
  memset(&pb_cfg, 0, sizeof(pb_cfg));
  pb_cfg.edge_width_px = 24.0f;
  pb_cfg.screen_width_px = 400.0f;
  pb_cfg.commit_threshold = 0.35f;
  pb_cfg.edge = CFC_SWIPE_EDGE_START;

  swipe = NULL;
  progress_sig = NULL;
  rc = cfc_predictive_back_create(NULL, &pb_cfg, &swipe);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_float64_create(0.0, &progress_sig);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_predictive_back_bind_progress_signal(swipe, progress_sig);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_predictive_back_bind_router(swipe, router);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Simulate user edge swipe from x=8px -> x=220px (53% > 35% threshold) */
  rc = cfc_predictive_back_on_pointer_down(swipe, 8.0f, 300.0f);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_predictive_back_on_pointer_move(swipe, 220.0f, 302.0f);
  if (rc != CFC_OK) {
    return rc;
  }
  committed = CFC_FALSE;
  rc = cfc_predictive_back_on_pointer_up(swipe, 220.0f, 302.0f, &committed);
  if (rc != CFC_OK) {
    return rc;
  }
  /* committed == CFC_TRUE and router automatically popped back to /login! */

  rc = cfc_predictive_back_destroy(&swipe);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_destroy(&progress_sig);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_router_destroy(&router);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

---

## 5. Room Database, Migrations, Nested Savepoints, DAOs & Live Queries

### 5.1 Defining an Entity Model (`c_orm_table_meta_t`)

```c
/* clang-format off */
#include <stddef.h>
#include "c_orm_inline_macros.h"
#include "cfc/cfc.h"
/* clang-format on */

typedef struct task_entity {
  int32_t id;
  char *title;
  int32_t completed;
  int32_t version;
} task_entity_t;

static const c_orm_column_meta_t g_task_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(task_entity_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("title", C_ORM_TYPE_STRING,
                        offsetof(task_entity_t, title), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("completed", C_ORM_TYPE_INT32,
                        offsetof(task_entity_t, completed), false, false, NULL,
                        false, false),
    C_ORM_DEFINE_COLUMN("version", C_ORM_TYPE_INT32,
                        offsetof(task_entity_t, version), false, false, NULL,
                        false, false)};

static const c_orm_table_meta_t g_task_meta = C_ORM_DEFINE_MODEL(
    "tasks", g_task_cols, 4u, sizeof(task_entity_t),
    "SELECT id, title, completed, version FROM tasks ORDER BY id ASC",
    "SELECT id, title, completed, version FROM tasks WHERE id = ?",
    "INSERT INTO tasks (id, title, completed, version) VALUES (?, ?, ?, ?)",
    "UPDATE tasks SET id = ?, title = ?, completed = ?, version = ? WHERE id = ?",
    "DELETE FROM tasks WHERE id = ?",
    "SELECT id, title, completed, version FROM tasks WHERE id = ?", false, 0u,
    0u, NULL, 0u);
```

### 5.2 Opening a Migrated Room DB, Nested Savepoints & Live Observed Queries

```c
static CFC_NO_DISCARD cfc_error_e free_task_array_payload_cb(
    cfc_signal_payload_u val) {
  cfc_error_e rc;
  cfc_room_array_t *arr;

  arr = (cfc_room_array_t *)val.ptr_val;
  if (arr == NULL) {
    return CFC_OK;
  }
  rc = cfc_room_array_free(&g_task_meta, arr);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_free_ptr(arr);
}

static CFC_NO_DISCARD cfc_error_e seed_tasks_tx_cb(cfc_room_db_t *db,
                                                   void *userdata) {
  cfc_error_e rc;
  cfc_room_dao_t *dao;
  task_entity_t t1;
  task_entity_t t2;

  dao = (cfc_room_dao_t *)userdata;
  t1.id = 1;
  t1.title = (char *)"Write ARCHITECTURE.md";
  t1.completed = 1;
  t1.version = 1;
  rc = cfc_room_dao_insert(dao, &t1);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Nested savepoint: rolled back without aborting t1 or firing observers! */
  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    return rc;
  }
  t2.id = 2;
  t2.title = (char *)"Discarded draft";
  t2.completed = 0;
  t2.version = 1;
  rc = cfc_room_dao_insert(dao, &t2);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_room_db_rollback_transaction(db);
}

static CFC_NO_DISCARD cfc_error_e room_live_dao_example(void) {
  cfc_error_e rc;
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_signal_t *live_all_sig;
  void *raw_ptr;
  const cfc_room_array_t *snapshot;

  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.schema_version = 1u;
  cfg.target_schema_ddl =
      "CREATE TABLE tasks ("
      "  id INTEGER PRIMARY KEY,"
      "  title TEXT NOT NULL,"
      "  completed INTEGER NOT NULL,"
      "  version INTEGER NOT NULL"
      ");";
  cfg.enable_foreign_keys = CFC_TRUE;

  db = NULL;
  dao = NULL;
  rc = cfc_room_db_open(&cfg, &db);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_dao_create(db, &g_task_meta, &dao);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Subscribe to a live signal holding all hydrated rows (important: pass a
   * custom destructor when entities contain owned heap strings like title!) */
  live_all_sig = NULL;
  rc = cfc_room_dao_observe_all(dao, free_task_array_payload_cb, &live_all_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Execute outer transaction + nested savepoint; live_all_sig refreshes ONCE
   * upon outermost commit! */
  rc = cfc_room_db_run_in_transaction(db, seed_tasks_tx_cb, dao);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_signal_ptr_get(live_all_sig, &raw_ptr);
  if (rc != CFC_OK) {
    return rc;
  }
  snapshot = (const cfc_room_array_t *)raw_ptr;
  printf("Live task count after commit: " CFC_SIZE_FMT "\n",
         CFC_CAST_SIZE(snapshot->length));

  /* Export ":memory:" database snapshot to disk (e.g., WASM IDBFS/OPFS sync) */
  rc = cfc_room_db_export_file(db, "tasks_backup.sqlite");
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_room_dao_destroy(&dao);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_db_close(&db);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

> [!TIP]
> **Memory Ownership of Hydrated Entities**: Single-row `cfc_room_dao_find_by_id_*` populates a caller-allocated struct whose `C_ORM_TYPE_STRING` fields are heap-allocated; release those inner strings with `cfc_room_entity_free_fields(&meta, &entity)`. Multi-row queries (`find_all`, `find_paginated`, `select_raw`) populate a zero-initialized `cfc_room_array_t arr = {NULL, 0, 0}`; release both element strings and `arr.data` in one call via `cfc_room_array_free(&meta, &arr)`.

---

## 6. Offline-First Sync (`NetworkBoundResource`), OAuth2, Conflicts & Real-Time SSE/WS

### 6.1 Attaching Offline Outbox Tracking, OAuth2 401 Refresh & Custom 3-Way Merge

```c
/* clang-format off */
#include <string.h>
#include "cfc/room_sync.h"
/* clang-format on */

/* Custom 3-way conflict resolver invoked on HTTP 409/412 or dirty pull hit */
static CFC_NO_DISCARD cfc_error_e resolve_task_conflict_cb(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution) {
  const task_entity_t *loc;
  const task_entity_t *srv;
  task_entity_t *merged;

  if (sync == NULL || pk_text == NULL ||
      (userdata == NULL && local_entity == NULL) || local_entity == NULL ||
      server_entity == NULL) {
    *out_resolution = CFC_RESOLVE_USE_SERVER;
    return CFC_OK;
  }

  loc = (const task_entity_t *)local_entity;
  srv = (const task_entity_t *)server_entity;
  merged = (task_entity_t *)out_merged_entity;

  merged->id = srv->id;
  /* Keep server's canonical title, OR-merge completion status */
  merged->title = srv->title;
  merged->completed = (loc->completed != 0 || srv->completed != 0) ? 1 : 0;
  merged->version = srv->version + 1;

  *out_resolution = CFC_RESOLVE_USE_MERGED;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e configure_offline_sync(
    cfc_room_dao_t *task_dao, struct HttpClient *http_client,
    c_orm_oauth2_token_t *oauth_tok, struct CmpProgressBinding *progress,
    cfc_room_sync_t **out_sync) {
  cfc_error_e rc;
  cfc_room_sync_config_t scfg;
  cfc_room_sync_t *sync;
  cfc_signal_t *dirty_count_sig;

  memset(&scfg, 0, sizeof(scfg));
  scfg.http_client = http_client;
  scfg.collection_url = "https://api.example.com/v1/tasks";
  scfg.oauth2_token = oauth_tok;
  scfg.oauth2_refresh_url = "https://auth.example.com/oauth/token";
  scfg.oauth2_client_id = "desktop-client";
  scfg.progress_binding = progress;
  scfg.conflict_policy = CFC_CONFLICT_CUSTOM;
  scfg.conflict_resolver_fn = resolve_task_conflict_cb;
  scfg.use_patch_for_updates = CFC_TRUE;

  sync = NULL;
  rc = cfc_room_sync_create(task_dao, &scfg, &sync);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Bind a UI badge directly to the pending offline outbox mutation counter */
  rc = cfc_room_sync_get_pending_dirty_count_signal(sync, &dirty_count_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  /* While offline, normal cfc_room_dao_insert / update / delete calls coalesce
   * automatically inside _cfc_room_sync_outbox. When connectivity returns: */
  rc = cfc_room_sync_run(sync);
  if (rc != CFC_OK) {
    return rc;
  }

  *out_sync = sync;
  return CFC_OK;
}
```

### 6.2 Real-Time Server-Sent Events (SSE) & WebSocket Push Integration

Pass `cfc_room_sync_sse_adapter_cb` or `cfc_room_sync_ws_adapter_cb` directly to `c-abstract-http`'s streaming listeners with `user_data = sync`—or feed raw JSON frames from any transport:

```c
static CFC_NO_DISCARD cfc_error_e on_push_notification(cfc_room_sync_t *sync) {
  const char *delta =
      "{\"table\":\"tasks\",\"action\":\"upsert\","
      "\"entity\":{\"id\":7,\"title\":\"Pushed via WS\",\"completed\":0,"
      "\"version\":1}}";
  return cfc_room_sync_handle_realtime_json(sync, delta, strlen(delta));
}
```

---

## 7. Reactive DataSources & SQL-Safe Room Paging

### 7.1 Parameterized Room Paging for DataGrids & TableViews

```c
/* clang-format off */
#include "cfc/room_paging.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e room_paging_example(cfc_room_dao_t *dao) {
  cfc_error_e rc;
  cfc_data_source_t *ds;
  cfc_room_paging_t *paging;
  cfc_sort_descriptor_t sort_desc;
  cfc_filter_descriptor_t filter_desc;
  const cfc_room_array_t *page_items;
  cfc_data_source_state_t state;

  ds = NULL;
  paging = NULL;
  /* Automatically loads initial page [0, 25) and subscribes to table commits */
  rc = cfc_room_paging_create(dao, 25u, &ds, &paging);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Filter WHERE title LIKE '%ARCH%' (validated against g_task_meta columns) */
  filter_desc.column_id = "title";
  filter_desc.op = CFC_FILTER_CONTAINS;
  filter_desc.query = "ARCH";
  rc = cfc_data_source_set_filters(ds, &filter_desc, 1u);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Sort ORDER BY id DESC */
  sort_desc.column_id = "id";
  sort_desc.direction = CFC_SORT_DESC;
  rc = cfc_data_source_set_sorts(ds, &sort_desc, 1u);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Inspect current page entities & total row count */
  rc = cfc_room_paging_get_current_items(paging, &page_items);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_data_source_get_state(ds, &state);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Note: ds is owned by paging and freed automatically by destroy */
  return cfc_room_paging_destroy(&paging);
}
```

---

## 8. Headless Reactive Forms, ControlValueAccessor (CVA), Async Validation & Wizards

### 8.1 Binding a Custom UI Widget via `cfc_cva_t`

```c
/* clang-format off */
#include <string.h>
#include "cfc/cva.h"
#include "cfc/form_control.h"
#include "cfc/string_safe.h"
/* clang-format on */

typedef struct mock_textbox {
  char text[128];
  cfc_bool_e disabled;
  cfc_cva_change_cb on_change;
  void *change_ud;
  cfc_cva_touch_cb on_touch;
  void *touch_ud;
} mock_textbox_t;

static CFC_NO_DISCARD cfc_error_e textbox_write_val_cb(
    void *widget, cfc_signal_payload_u value) {
  mock_textbox_t *tb;
  tb = (mock_textbox_t *)widget;
  return cfc_strcpy_s(tb->text, sizeof(tb->text),
                      (value.str_val != NULL) ? value.str_val : "");
}

static CFC_NO_DISCARD cfc_error_e textbox_reg_change_cb(void *widget,
                                                        cfc_cva_change_cb cb,
                                                        void *userdata) {
  mock_textbox_t *tb;
  tb = (mock_textbox_t *)widget;
  tb->on_change = cb;
  tb->change_ud = userdata;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e textbox_reg_touch_cb(void *widget,
                                                       cfc_cva_touch_cb cb,
                                                       void *userdata) {
  mock_textbox_t *tb;
  tb = (mock_textbox_t *)widget;
  tb->on_touch = cb;
  tb->touch_ud = userdata;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e textbox_set_disabled_cb(
    void *widget, cfc_bool_e is_disabled) {
  mock_textbox_t *tb;
  tb = (mock_textbox_t *)widget;
  tb->disabled = is_disabled;
  return CFC_OK;
}
```

### 8.2 Debounced Async Validation & Multi-Step `cfc_wizard_t`

```c
/* clang-format off */
#include "cfc/form_wizard.h"
/* clang-format on */

typedef struct async_check_state {
  uint64_t pending_ticket;
} async_check_state_t;

static CFC_NO_DISCARD cfc_error_e check_username_async_cb(
    cfc_form_control_t *ctrl, cfc_signal_payload_u value, uint64_t ticket_id,
    void *userdata) {
  async_check_state_t *st;
  if (ctrl == NULL || value.str_val == NULL) {
    return CFC_ERR_INVAL;
  }
  st = (async_check_state_t *)userdata;
  /* Record ticket_id for completion when HTTP availability check finishes */
  st->pending_ticket = ticket_id;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e signup_wizard_example(void) {
  cfc_error_e rc;
  cfc_signal_payload_u init_val;
  cfc_form_control_config_t ccfg;
  cfc_form_container_config_t gcfg;
  cfc_wizard_config_t wcfg;
  cfc_form_control_t *email_ctrl;
  cfc_form_control_t *user_ctrl;
  cfc_form_group_t *step1_grp;
  cfc_form_group_t *step2_grp;
  cfc_wizard_t *wizard;
  mock_textbox_t email_tb;
  cfc_cva_t email_cva;
  async_check_state_t async_st;
  size_t min_user_len;

  memset(&init_val, 0, sizeof(init_val));
  init_val.str_val = (char *)"";

  /* Step 1: Email control bound to mock_textbox_t */
  email_ctrl = NULL;
  rc = cfc_form_control_create(init_val, CFC_SIGNAL_TYPE_STRING, NULL,
                               &email_ctrl);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_control_add_validator(email_ctrl, cfc_validator_required, NULL);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_control_add_validator(email_ctrl, cfc_validator_email, NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&email_tb, 0, sizeof(email_tb));
  memset(&email_cva, 0, sizeof(email_cva));
  email_cva.widget = &email_tb;
  email_cva.write_value_fn = textbox_write_val_cb;
  email_cva.register_on_change_fn = textbox_reg_change_cb;
  email_cva.register_on_touched_fn = textbox_reg_touch_cb;
  email_cva.set_disabled_state_fn = textbox_set_disabled_cb;
  rc = cfc_form_control_bind_cva(email_ctrl, &email_cva);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Step 2: Debounced (300ms) + async-validated username control */
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.debounce_ms = 300u;
  user_ctrl = NULL;
  rc = cfc_form_control_create(init_val, CFC_SIGNAL_TYPE_STRING, &ccfg,
                               &user_ctrl);
  if (rc != CFC_OK) {
    return rc;
  }
  min_user_len = 3u;
  rc = cfc_form_control_add_validator(user_ctrl, cfc_validator_min_length,
                                      &min_user_len);
  if (rc != CFC_OK) {
    return rc;
  }
  async_st.pending_ticket = 0u;
  rc = cfc_form_control_set_async_validator(user_ctrl, check_username_async_cb,
                                            &async_st);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Assemble owned FormGroups and Wizard */
  memset(&gcfg, 0, sizeof(gcfg));
  gcfg.owns_children = CFC_TRUE;
  step1_grp = NULL;
  step2_grp = NULL;
  rc = cfc_form_group_create(&gcfg, &step1_grp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_group_add_control(step1_grp, "email", email_ctrl);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_group_create(&gcfg, &step2_grp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_group_add_control(step2_grp, "username", user_ctrl);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&wcfg, 0, sizeof(wcfg));
  wcfg.owns_groups = CFC_TRUE;
  wizard = NULL;
  rc = cfc_wizard_create(&wcfg, &wizard);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_wizard_add_page(wizard, "account", step1_grp);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_wizard_add_page(wizard, "handle", step2_grp);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Attempting cfc_wizard_next() while email is empty marks email touched and
   * returns CFC_ERR_VALIDATION */
  rc = cfc_wizard_next(wizard);
  if (rc != CFC_ERR_VALIDATION) {
    return rc;
  }

  /* Simulate user typing a valid email into the bound textbox widget */
  init_val.str_val = (char *)"ada@lovelace.org";
  rc = email_tb.on_change(init_val, email_tb.change_ud);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_wizard_next(wizard);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Type username -> control enters PENDING until 300ms debounce + async check */
  init_val.str_val = (char *)"ada_l";
  rc = cfc_form_control_set_value(user_ctrl, init_val);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_control_tick(user_ctrl, 300u);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_form_control_complete_async_validation(
      user_ctrl, async_st.pending_ticket, CFC_TRUE, NULL);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Final step advances wizard to is_complete == CFC_TRUE! */
  rc = cfc_wizard_next(wizard);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Destroying wizard destroys owned groups and their owned controls */
  rc = cfc_wizard_destroy(&wizard);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

---

## 9. Cross-Platform Preferences & Encrypted Secret Store

```c
/* clang-format off */
#include <string.h>
#include "cfc/preferences.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e preferences_and_secrets_example(void) {
  static const unsigned char master_key[32] = {
      0x10u, 0x11u, 0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u,
      0x18u, 0x19u, 0x1Au, 0x1Bu, 0x1Cu, 0x1Du, 0x1Eu, 0x1Fu,
      0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u,
      0x28u, 0x29u, 0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Eu, 0x2Fu};
  cfc_error_e rc;
  cfc_preferences_config_t pcfg;
  cfc_preferences_t *prefs;
  cfc_signal_payload_u def_val;
  cfc_signal_t *font_size_sig;
  char *api_token;
  void *raw_tok;

  memset(&pcfg, 0, sizeof(pcfg));
  /* Choose CFS_JSON (atomic disk JSON), ROOM_SQLITE, WASM_STORAGE, or MEMORY */
  pcfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  pcfg.file_path = "app_settings.json";
  pcfg.auto_flush = CFC_TRUE;

  prefs = NULL;
  rc = cfc_preferences_open(&pcfg, &prefs);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Observe a preference key as a live reactive INT32 signal (default: 14) */
  memset(&def_val, 0, sizeof(def_val));
  def_val.i32_val = 14;
  font_size_sig = NULL;
  rc = cfc_preferences_observe_key(prefs, "editor.font_size", def_val,
                                   CFC_SIGNAL_TYPE_INT32, &font_size_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Updating the preference automatically emits 18 on font_size_sig! */
  rc = cfc_preferences_set_int32(prefs, "editor.font_size", 18);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Configure 256-bit master key & store ChaCha20-HMAC-SHA256 secret (0600) */
  rc = cfc_preferences_set_encryption_key(prefs, master_key,
                                          sizeof(master_key));
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_secret(prefs, "oauth.refresh_token",
                                  "rt_live_9876543210abcdef");
  if (rc != CFC_OK) {
    return rc;
  }

  /* Decrypt, use, scrub plaintext from RAM (LTO-safe), and free */
  api_token = NULL;
  rc = cfc_preferences_get_secret(prefs, "oauth.refresh_token", &api_token);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_secure_zero(api_token, strlen(api_token));
  if (rc != CFC_OK) {
    return rc;
  }
  raw_tok = (void *)api_token;
  rc = cfc_free(&raw_tok);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_preferences_close(&prefs);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

---

## 10. Headless Internationalization (I18n), RTL Binding, Plurals & Formatters

```c
/* clang-format off */
#include <stdio.h>
#include "cfc/i18n.h"
/* clang-format on */

static CFC_NO_DISCARD cfc_error_e i18n_catalog_and_formatters_example(void) {
  cfc_error_e rc;
  cfc_i18n_config_t icfg;
  cfc_i18n_t *i18n;
  cfc_signal_t *rtl_sig;
  cfc_bool_e is_rtl;
  cfc_i18n_arg_t args[1];
  cfc_i18n_plural_forms_t forms;
  const char *plural_tpl;
  char msg_buf[128];
  char price_buf[64];
  char date_buf[64];

  memset(&icfg, 0, sizeof(icfg));
  icfg.default_locale = "en-US";
  icfg.fallback_locale = "en";

  i18n = NULL;
  rc = cfc_i18n_create(&icfg, &i18n);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Supports both nested objects and flat dot-delimited keys */
  rc = cfc_i18n_load_catalog_json(
      i18n, "en",
      "{\"nav\":{\"welcome\":\"Welcome back, {{user}}!\"}}");
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_i18n_load_catalog_json(
      i18n, "ar",
      "{\"nav.welcome\":\"مرحباً بعودتك، {{user}}!\"}");
  if (rc != CFC_OK) {
    return rc;
  }

  /* Bind layout engine or cfc_predictive_back_set_rtl to rtl_signal */
  rtl_sig = NULL;
  rc = cfc_i18n_get_rtl_signal(i18n, &rtl_sig);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Switch to Arabic (Saudi Arabia): falls back ar-SA -> ar & flips RTL TRUE */
  rc = cfc_i18n_set_locale(i18n, "ar-SA");
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_signal_bool_get(rtl_sig, &is_rtl);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Catalog lookup + {{user}} placeholder interpolation in one call */
  args[0].key = "user";
  args[0].value = "Sam";
  rc = cfc_i18n_tr_interpolate(i18n, "nav.welcome", args, 1u, msg_buf,
                               sizeof(msg_buf));
  if (rc != CFC_OK) {
    return rc;
  }

  /* 6-form CLDR pluralization (Arabic dual n == 2 selects forms.two!) */
  memset(&forms, 0, sizeof(forms));
  forms.zero = "لا رسائل";
  forms.one = "رسالة واحدة";
  forms.two = "رسالتان";
  forms.few = "بضع رسائل";
  forms.many = "عدة رسائل";
  forms.other = "رسائل";
  rc = cfc_i18n_pluralize("ar-SA", 2, &forms, &plural_tpl);
  if (rc != CFC_OK) {
    return rc;
  }

  /* Locale-aware ISO 4217 currency & Year-2038-safe 64-bit millisecond dates */
  rc = cfc_i18n_format_currency("de-DE", "EUR", 12345.67, price_buf,
                                sizeof(price_buf));
  if (rc != CFC_OK) {
    return rc;
  }
  /* 2050-06-15T14:30:00.000Z == 2538916200000 ms */
  rc = cfc_i18n_format_date("en-US", ((int64_t)2538916200) * 1000,
                            "%Y-%m-%d %H:%M:%S", date_buf, sizeof(date_buf));
  if (rc != CFC_OK) {
    return rc;
  }

  printf("RTL=%d | %s | %s | %s | %s\n", (int)is_rtl, msg_buf, plural_tpl,
         price_buf, date_buf);

  rc = cfc_i18n_destroy(&i18n);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_signal_graph_shutdown_default();
}
```

---

## 11. Deterministic Unit Testing & Fault-Injection Idioms

When building tests against `c-frontend-core` (`-DBUILD_TESTING=ON`, defining `CFC_TESTING=1`):

1. **Zero Global Leaks Between Tests**:
   - Either pass an isolated `cfc_signal_graph_t *` to `router`, `room`, `data_source`, `forms`, `preferences`, and `i18n` configurations (asserting `cfc_signal_graph_destroy(&graph) == CFC_OK`, which returns `CFC_ERR_CONFLICT` if your test leaked any live signal/computed/effect!), or call `cfc_signal_graph_shutdown_default()` at the end of each test.
2. **Ephemeral Backends**:
   - Use `":memory:"` for `cfc_room_db_open`, `CFC_PREFS_BACKEND_MEMORY` for `cfc_preferences_open`, `clock_fn` on `cfc_room_sync_config_t` for deterministic timestamps, and `cfc_form_control_tick` for instant zero-sleep debounce expiry.
3. **Exhaustive OOM Sweep Loop**:
   - Verify that your own application logic leaks zero memory and returns `CFC_ERR_NOMEM` cleanly on every intermediate allocation failure:

```c
#ifdef CFC_TESTING
static CFC_NO_DISCARD cfc_error_e verify_oom_resilience(void) {
  int n;
  cfc_error_e rc;
  cfc_error_e rst_rc;

  for (n = 0; n < 64; ++n) {
    rc = cfc_mock_alloc_set(1, n);
    if (rc != CFC_OK) {
      return rc;
    }
    rc = my_application_operation();
    rst_rc = cfc_mock_alloc_reset();
    if (rst_rc != CFC_OK) {
      return rst_rc;
    }
    if (rc == CFC_OK) {
      /* Operation completed within n allocations! */
      return CFC_OK;
    }
    if (rc != CFC_ERR_NOMEM) {
      /* Unexpected error code during OOM sweep */
      return rc;
    }
  }
  return CFC_OK;
}
#endif
```

---

## 12. Troubleshooting & Complete `cfc_error_e` Reference

| Enumerator | Code | Meaning & Common Causes | Resolution |
| :--- | :---: | :--- | :--- |
| `CFC_OK` | `0` | Operation succeeded. | Proceed and read `*out_*` results. |
| `CFC_ERR_NOMEM` | `1` | Heap or arena allocation returned `NULL`. | Free unused caches, grow fixed arena backing capacity, or propagate OOM upward. |
| `CFC_ERR_INVAL` | `2` | `NULL` required pointer, empty key/path, type mismatch on typed signal getter (e.g. calling `int32_get` on a `STRING` signal), non-power-of-two arena alignment, or unknown `room_paging` sort/filter `column_id`. | Check non-NULL preconditions, signal payload tags (`cfc_signal_get_type`), and `c_orm_table_meta_t` column names. |
| `CFC_ERR_NOT_FOUND` | `3` | Missing route match, missing query/route parameter, absent DB primary key, missing preference key, or untranslated I18n catalog key. | Register a `/*` fallback route, treat optional query params (`rc == CFC_ERR_NOT_FOUND`) gracefully, or use `cfc_i18n_get_or_key`. |
| `CFC_ERR_IO` | `4` | Filesystem read/write/rename/permission error (`c-fs`) or WASM storage failure. | Verify parent directory existence, disk space, and write permissions. |
| `CFC_ERR_DB` | `5` | SQLite / `c-orm` driver SQL error, constraint violation, or statement failure. | Verify table DDL matches `c_orm_table_meta_t` queries and foreign-key constraints. |
| `CFC_ERR_NETWORK` | `6` | Transport connection, DNS, TLS, or timeout failure in `c-abstract-http`. | Keep mutations queued in `_cfc_room_sync_outbox` and retry `cfc_room_sync_run` on reconnect. |
| `CFC_ERR_HTTP_STATUS` | `7` | Unexpected remote HTTP 4xx/5xx response outside handled `304`/`401`/`409`/`412`. | Inspect server endpoint URL and payload schema compatibility. |
| `CFC_ERR_AUTH` | `8` | HTTP `401`/`403` without refresh credentials, or OAuth2 `refresh_token` grant rejected. | Prompt the user to re-authenticate and update `oauth2_token`. |
| `CFC_ERR_CONFLICT` | `9` | Duplicate registry/group/wizard key; destroying a `cfc_signal_graph_t` while live nodes remain; attaching a form node to two parents; unmigratable DB schema version without destructive fallback; optimistic version mismatch (`update_optimistic`); or unresolved sync `409`/`412` conflict. | Destroy all signals before `cfc_signal_graph_destroy`, reload stale optimistic entities, or configure a `cfc_room_conflict_policy_e`. |
| `CFC_ERR_VALIDATION` | `10` | `cfc_wizard_next` / `cfc_wizard_go_to_index` blocked because an active or intermediate page `cfc_form_group_t` is `INVALID` or `PENDING`. | Keep user on the highlighted step (fields are automatically marked touched to display errors). |
| `CFC_ERR_PARSE` | `11` | Malformed `%XX` / `%00` URI percent-encoding, invalid JSON syntax (`cdd-c`), unclosed `[` in `cfc_pattern_match`, unclosed `{{` in `cfc_i18n_interpolate`, or unknown `%` token in `cfc_i18n_format_date`. | Sanitize external input strings and check template/pattern syntax. |
| `CFC_ERR_OVERFLOW` | `12` | Integer multiplication overflow in `calloc`, or destination buffer capacity (`dst_cap` / `out_cap`) too small in `string_safe`, `router_escape_js_string`, `room_sync_get_cursor`, or `i18n_format_*`. | Allocate a larger output buffer and retry. |
| `CFC_ERR_EMPTY_STACK` | `13` | `cfc_router_back`/`forward` on an empty branch, `cfc_wizard_prev` at step `0`, `cfc_room_db_commit`/`rollback` outside an active transaction, or `cfc_signal_batch_end`/`untracked_end` without a matching `*_begin`. | Balance `begin`/`end` scopes or check `can_go_back` / `tx_depth` beforehand. |
| `CFC_ERR_CYCLE` | `14` | Self-referential or cyclic dependency in `cfc_computed_t` / `cfc_effect_t`, or cyclic `FormGroup` / `FormArray` containment. | Break the cycle using `cfc_signal_peek` or acyclic container hierarchies. |
| `CFC_ERR_GUARD_BLOCKED` | `15` | A `can_deactivate` or `can_activate` route guard returned `CFC_GUARD_BLOCK`. | Expected control flow when blocking navigation (e.g., unsaved form changes dialog). |
| `CFC_ERR_REDIRECT_LOOP` | `16` | Route guards chained more than `max_redirect_hops` (default `8`) redirects. | Ensure redirect targets (such as `"/login"`) return `CFC_GUARD_ALLOW`. |
| `CFC_ERR_CANCELLED` | `17` | `CmpProgressBinding.cancel_requested` was set mid-sync in `cfc_room_sync_*`. | Expected cooperative cancellation; already-pushed outbox rows remain safely marked `CLEAN`. |
| `CFC_ERR_SYNC` | `18` | OS mutex init/lock/unlock/destroy failure or `cfc_ui_dispatcher_t` queue rejection. | Ensure mutex handles remain valid until all worker threads join. |
| `CFC_ERR_CRYPTO` | `19` | `ChaCha20-HMAC-SHA256` authentication tag mismatch (tampered ciphertext or wrong 32-byte master key) in `cfc_preferences_get_secret`. | Verify the exact 32-byte encryption key is configured prior to `get_secret`, or clear corrupted secret storage. |
| `CFC_ERR_UNSUPPORTED` | `20` | Calling a signal/Backend endpoint compiled out via `CFC_ENABLE_*=OFF` (e.g. `CFC_NO_SIGNALS` or `CFC_NO_ROOM`), or calling `cfc_data_source_fetch_page` without a registered `fetch_page_fn`. | Enable the required CMake subsystem option or register the missing callback. |
