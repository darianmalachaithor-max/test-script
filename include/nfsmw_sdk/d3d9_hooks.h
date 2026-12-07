/*
 * nfsmw_sdk/d3d9_hooks.h — hook the Direct3D9 render loop (opt-in).
 *
 * NFSMW renders through D3D9. Hooking IDirect3DDevice9::EndScene is the
 * gateway to overlays, ImGui, custom HUD, screenshots, debug draws — the
 * single biggest "mod anything visual" unlock.
 *
 * This header is NOT pulled in by the umbrella. Include it explicitly.
 * It is self-contained: the device is treated as an opaque COM object
 * and hooked by its fixed vtable indices, so it needs NO d3d9.lib and
 * NO DirectX headers (stays kernel32-only like the core SDK). Your
 * callback receives the raw IDirect3DDevice9* — cast it to the real
 * type in your own code if you include <d3d9.h> for drawing/ImGui.
 *
 *   #include <nfsmw_sdk/d3d9_hooks.h>
 *
 *   static void on_frame(void* dev) {  // IDirect3DDevice9*
 *       // draw your overlay here (every presented frame)
 *   }
 *
 *   NFSMW_PLUGIN_MAIN() {
 *       nfsmw_d3d9_install(on_frame, 0);
 *       return NFSMW_OK;
 *   }
 *
 * C++: nfsmw::on_endscene([](void* dev){ ... });
 *
 * Mechanism: continuously monitor the engine's IDirect3DDevice9* global,
 * VMT-hook both Present and EndScene plus optional Reset, repair safe
 * hook removals, and route only the recurring callback to the consumer.
 */

#ifndef NFSMW_SDK_D3D9_HOOKS_H
#define NFSMW_SDK_D3D9_HOOKS_H

#include "platform.h"
#include "hooks.h"

/* Engine global: IDirect3DDevice9** (RE DB: idirect3d9device_ptr). */
#ifndef NFSMW_D3D9_DEVICE_PTR
#define NFSMW_D3D9_DEVICE_PTR 0x00982BDCu
#endif

/* Fixed IDirect3DDevice9 vtable slot indices (x86, COM standard).
 * Cross-checked against the engine's own byte offsets in the RE DB:
 *   EndScene = idx 42 (engine vt[0xA8] = 42*4)
 *   Present  = idx 17 (engine vt[0x44] = 17*4)
 *   Reset    = idx 16 */
#define NFSMW_D3D9_VT_RESET     16
#define NFSMW_D3D9_VT_PRESENT   17
#define NFSMW_D3D9_VT_ENDSCENE  42

#ifndef NFSMW_D3D9_WAIT_POLL_MS
#define NFSMW_D3D9_WAIT_POLL_MS 50
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*nfsmw_d3d9_endscene_cb)(void *device /*IDirect3DDevice9* */);
typedef void (*nfsmw_d3d9_reset_cb)(void *device, int post /*0=pre,1=post*/);
typedef void (*nfsmw_d3d9_status_cb)(const char *message, void *device);

/* HRESULT __stdcall EndScene(IDirect3DDevice9*) */
typedef long (NFSMW_STDCALL *nfsmw__endscene_fn)(void *self);
typedef long (NFSMW_STDCALL *nfsmw__reset_fn)(void *self, void *pp);
typedef long (NFSMW_STDCALL *nfsmw__present_fn)(
    void *self, const RECT *source, const RECT *destination,
    HWND window, const RGNDATA *dirty_region);

static nfsmw_d3d9_endscene_cb nfsmw__es_cb     = 0;
static nfsmw_d3d9_reset_cb    nfsmw__rs_cb     = 0;
static nfsmw_d3d9_status_cb   nfsmw__status_cb = 0;
static nfsmw__endscene_fn     nfsmw__es_orig   = 0;
static nfsmw__present_fn      nfsmw__pr_orig   = 0;
static nfsmw__reset_fn        nfsmw__rs_orig   = 0;
static volatile LONG          nfsmw__d3d9_done = 0;
static volatile LONG          nfsmw__d3d9_stop = 0;
static volatile LONG          nfsmw__d3d9_es_hooked = 0;
static volatile LONG          nfsmw__d3d9_pr_hooked = 0;
static volatile LONG          nfsmw__d3d9_rs_hooked = 0;
static volatile LONG          nfsmw__d3d9_prefer_present = 0;
static volatile LONG          nfsmw__d3d9_endscene_count = 0;
static volatile LONG          nfsmw__d3d9_present_count = 0;
static volatile DWORD         nfsmw__d3d9_endscene_heartbeat = 0;
static volatile DWORD         nfsmw__d3d9_present_heartbeat = 0;
static volatile LONG          nfsmw__d3d9_present_external = 0;
static volatile LONG          nfsmw__d3d9_endscene_external = 0;
static volatile DWORD         nfsmw__d3d9_last_endscene = 0;
static volatile DWORD         nfsmw__d3d9_hooked_at = 0;
static volatile LONG          nfsmw__d3d9_render_source = 0;
static volatile LONG          nfsmw__d3d9_frame_owner = 0;
static void                 **nfsmw__d3d9_vtbl = 0;
static void                  *nfsmw__d3d9_device = 0;
static HANDLE                 nfsmw__d3d9_thread = 0;

static void nfsmw__d3d9_status(const char *message, void *device) {
    if (nfsmw__status_cb)
        nfsmw__status_cb(message, device);
}

static void nfsmw__d3d9_callback_heartbeat(
        const char *kind, LONG count, void *device,
        volatile DWORD *last_logged) {
    const DWORD now = GetTickCount();
    if (count <= 20 || (LONG)(now - *last_logged) >= 5000) {
        char message[96];
        char *out = message;
        const char *prefix = "D3D9 ";
        while (*prefix) *out++ = *prefix++;
        while (*kind) *out++ = *kind++;
        const char *suffix = " callback count=";
        while (*suffix) *out++ = *suffix++;
        char digits[16];
        unsigned long value = count > 0 ? (unsigned long)count : 0;
        unsigned digitCount = 0;
        do {
            digits[digitCount++] =
                (char)('0' + (value % 10));
            value /= 10;
        } while (value && digitCount < sizeof(digits));
        while (digitCount)
            *out++ = digits[--digitCount];
        *out = '\0';
        nfsmw__d3d9_status(message, device);
        InterlockedExchange((volatile LONG*)last_logged, (LONG)now);
    }
}

static long NFSMW_STDCALL nfsmw__endscene_detour(void *self) {
    const LONG count = InterlockedIncrement(&nfsmw__d3d9_endscene_count);
    const DWORD now = GetTickCount();
    InterlockedExchange(
        (volatile LONG*)&nfsmw__d3d9_last_endscene, (LONG)now);
    nfsmw__d3d9_callback_heartbeat(
        "EndScene", count, self, &nfsmw__d3d9_endscene_heartbeat);
    if (nfsmw__d3d9_render_source != 1) {
        InterlockedExchange(&nfsmw__d3d9_render_source, 1);
        nfsmw__d3d9_status("D3D9 EndScene selected as render callback", self);
    }
    if (nfsmw__d3d9_frame_owner == 2) {
        InterlockedExchange(&nfsmw__d3d9_frame_owner, 0);
    } else {
        InterlockedExchange(&nfsmw__d3d9_frame_owner, 1);
        if (nfsmw__es_cb) nfsmw__es_cb(self);
    }
    return nfsmw__es_orig ? nfsmw__es_orig(self) : 0;
}

static long NFSMW_STDCALL nfsmw__present_detour(
        void *self, const RECT *source, const RECT *destination,
        HWND window, const RGNDATA *dirty_region) {
    const LONG count = InterlockedIncrement(&nfsmw__d3d9_present_count);
    nfsmw__d3d9_callback_heartbeat(
        "Present", count, self, &nfsmw__d3d9_present_heartbeat);
    const DWORD now = GetTickCount();
    const DWORD lastEndScene = nfsmw__d3d9_last_endscene;
    const DWORD hookedAt = nfsmw__d3d9_hooked_at;
    const int endSceneRecently =
        lastEndScene && (LONG)(now - lastEndScene) <= 500;
    const LONG fallbackDelay = nfsmw__d3d9_prefer_present ? 250 : 1000;
    const int fallbackReady =
        !endSceneRecently && (LONG)(now - hookedAt) >= fallbackDelay;
    const LONG priorOwner = nfsmw__d3d9_frame_owner;
    InterlockedExchange(&nfsmw__d3d9_frame_owner, 0);
    if (fallbackReady && priorOwner != 1) {
        if (nfsmw__d3d9_render_source != 2) {
            InterlockedExchange(&nfsmw__d3d9_render_source, 2);
            nfsmw__d3d9_status(
                "D3D9 Present selected as render callback fallback", self);
        }
        InterlockedExchange(&nfsmw__d3d9_frame_owner, 2);
        if (nfsmw__es_cb) nfsmw__es_cb(self);
    }
    return nfsmw__pr_orig
        ? nfsmw__pr_orig(self, source, destination, window, dirty_region)
        : 0;
}

static long NFSMW_STDCALL nfsmw__reset_detour(void *self, void *pp) {
    if (nfsmw__rs_cb) nfsmw__rs_cb(self, 0);            /* pre  */
    long hr = nfsmw__rs_orig ? nfsmw__rs_orig(self, pp) : 0;
    if (nfsmw__rs_cb) nfsmw__rs_cb(self, 1);            /* post */
    return hr;
}

static int nfsmw__d3d9_ensure_slot(
        void **vtbl, int slot, void *detour,
        void **original_out, volatile LONG *hooked_flag) {
    if (!vtbl || IsBadReadPtr(&vtbl[slot], sizeof(void*)))
        return 0;
    if (vtbl[slot] == detour) {
        InterlockedExchange(hooked_flag, 1);
        return 1;
    }
    if (*original_out && vtbl[slot] != *original_out) {
        InterlockedExchange(hooked_flag, 0);
        return 0;
    }
    if (!nfsmw_vtable_hook(
            (uintptr_t)vtbl, slot, detour, original_out))
        return 0;
    InterlockedExchange(hooked_flag, 1);
    return 2;
}

static void nfsmw__d3d9_ensure_hooks(void *device, void **vtbl) {
    if (!device || !vtbl)
        return;
    const int present =
        nfsmw__d3d9_ensure_slot(
            vtbl, NFSMW_D3D9_VT_PRESENT, (void*)&nfsmw__present_detour,
            (void**)&nfsmw__pr_orig, &nfsmw__d3d9_pr_hooked);
    const int endScene =
        nfsmw__d3d9_ensure_slot(
            vtbl, NFSMW_D3D9_VT_ENDSCENE, (void*)&nfsmw__endscene_detour,
            (void**)&nfsmw__es_orig, &nfsmw__d3d9_es_hooked);
    int reset =
        !nfsmw__rs_cb ||
        nfsmw__d3d9_ensure_slot(
            vtbl, NFSMW_D3D9_VT_RESET, (void*)&nfsmw__reset_detour,
            (void**)&nfsmw__rs_orig, &nfsmw__d3d9_rs_hooked);

    if (present)
        InterlockedExchange(&nfsmw__d3d9_present_external, 0);
    else if (nfsmw__pr_orig &&
             InterlockedCompareExchange(
                 &nfsmw__d3d9_present_external, 1, 0) == 0)
        nfsmw__d3d9_status(
            "D3D9 Present slot externally owned; EndScene remains active",
            device);
    if (endScene)
        InterlockedExchange(&nfsmw__d3d9_endscene_external, 0);
    else if (nfsmw__es_orig &&
             InterlockedCompareExchange(
                 &nfsmw__d3d9_endscene_external, 1, 0) == 0)
        nfsmw__d3d9_status(
            "D3D9 EndScene slot externally owned; Present remains active",
            device);

    if (nfsmw__d3d9_vtbl == vtbl) {
        if (present == 2)
            nfsmw__d3d9_status("D3D9 Present slot repaired", device);
        if (endScene == 2)
            nfsmw__d3d9_status("D3D9 EndScene slot repaired", device);
        if (reset == 2)
            nfsmw__d3d9_status("D3D9 Reset slot repaired", device);
    }

    if (nfsmw__d3d9_device != device) {
        if (nfsmw__d3d9_device)
            nfsmw__d3d9_status("D3D9 device pointer changed", device);
        nfsmw__d3d9_device = device;
    }
    if (nfsmw__d3d9_vtbl != vtbl) {
        nfsmw__d3d9_vtbl = vtbl;
        if (present && endScene && reset)
            nfsmw__d3d9_status(
                "D3D9 dual Present/EndScene monitor attached", device);
        else
            nfsmw__d3d9_status("D3D9 hook attachment incomplete", device);
        InterlockedExchange(
            (volatile LONG*)&nfsmw__d3d9_hooked_at, (LONG)GetTickCount());
        InterlockedExchange(&nfsmw__d3d9_render_source, 0);
    }
}

static DWORD WINAPI nfsmw__d3d9_worker(LPVOID lpv) {
    (void)lpv;
    void **dev = 0;
    if (nfsmw__status_cb)
        nfsmw__d3d9_status("D3D9 hook worker waiting for a live device", 0);
    for (;;) {
        if (nfsmw__d3d9_stop) return 0;
        void *d = 0;
        if (!IsBadReadPtr(
                (const void*)(uintptr_t)NFSMW_D3D9_DEVICE_PTR,
                sizeof(void*)))
            d = *(void**)NFSMW_D3D9_DEVICE_PTR;
        if (d && !IsBadReadPtr(d, sizeof(void*))) {
            dev = (void**)d;
            break;
        }
        Sleep(NFSMW_D3D9_WAIT_POLL_MS);
    }
    for (;;) {
        if (nfsmw__d3d9_stop) return 0;
        void *device = 0;
        if (!IsBadReadPtr(
                (const void*)(uintptr_t)NFSMW_D3D9_DEVICE_PTR,
                sizeof(void*)))
            device = *(void**)NFSMW_D3D9_DEVICE_PTR;
        if (device && !IsBadReadPtr(device, sizeof(void*))) {
            void **vtbl = *(void***)device;
            nfsmw__d3d9_ensure_hooks(device, vtbl);
            InterlockedExchange(&nfsmw__d3d9_done, 1);
        } else {
            InterlockedExchange(&nfsmw__d3d9_done, 0);
        }
        Sleep(NFSMW_D3D9_WAIT_POLL_MS);
    }
}

/* Install the render-loop hooks. endscene runs every presented frame.
 * reset may be NULL if you hold no D3D resources. Idempotent. A module
 * with an unload path should call nfsmw_d3d9_uninstall before it is freed. */
static inline void nfsmw_d3d9_install(nfsmw_d3d9_endscene_cb endscene,
                                      nfsmw_d3d9_reset_cb reset_cb) {
    nfsmw__d3d9_prefer_present = 0;
    nfsmw__status_cb = 0;
    static volatile LONG started = 0;
    nfsmw__es_cb = endscene;
    nfsmw__rs_cb = reset_cb;
    if (InterlockedCompareExchange(&started, 1, 0) != 0) return;
    InterlockedExchange(&nfsmw__d3d9_stop, 0);
    HANDLE h = CreateThread(NULL, 0, nfsmw__d3d9_worker, NULL, 0, NULL);
    if (h)
        nfsmw__d3d9_thread = h;
    else
        InterlockedExchange(&started, 0);
}

/* Monitor both slots and allow Present fallback sooner when the title does not
 * reliably call EndScene. EndScene remains preferred when it is recurring. */
static inline void nfsmw_d3d9_install_present(
        nfsmw_d3d9_endscene_cb frame_cb,
        nfsmw_d3d9_reset_cb reset_cb,
        nfsmw_d3d9_status_cb status_cb) {
    static volatile LONG started = 0;
    nfsmw__es_cb = frame_cb;
    nfsmw__rs_cb = reset_cb;
    nfsmw__status_cb = status_cb;
    InterlockedExchange(&nfsmw__d3d9_prefer_present, 1);
    if (InterlockedCompareExchange(&started, 1, 0) != 0) return;
    InterlockedExchange(&nfsmw__d3d9_stop, 0);
    HANDLE h = CreateThread(NULL, 0, nfsmw__d3d9_worker, NULL, 0, NULL);
    if (h)
        nfsmw__d3d9_thread = h;
    else
        InterlockedExchange(&started, 0);
}

/* Stop the worker and restore hook slots still owned by this module. */
static inline void nfsmw_d3d9_uninstall(void) {
    InterlockedExchange(&nfsmw__d3d9_stop, 1);
    nfsmw__es_cb = 0;
    nfsmw__rs_cb = 0;
    nfsmw__status_cb = 0;

    if (nfsmw__d3d9_thread) {
        WaitForSingleObject(nfsmw__d3d9_thread, INFINITE);
        CloseHandle(nfsmw__d3d9_thread);
        nfsmw__d3d9_thread = 0;
    }

    if (nfsmw__d3d9_vtbl) {
        if (nfsmw__d3d9_pr_hooked &&
            nfsmw__d3d9_vtbl[NFSMW_D3D9_VT_PRESENT] ==
                (void*)&nfsmw__present_detour)
            nfsmw_vtable_hook((uintptr_t)nfsmw__d3d9_vtbl,
                              NFSMW_D3D9_VT_PRESENT,
                              (void*)nfsmw__pr_orig, 0);
        if (nfsmw__d3d9_es_hooked &&
            nfsmw__d3d9_vtbl[NFSMW_D3D9_VT_ENDSCENE] ==
                (void*)&nfsmw__endscene_detour)
            nfsmw_vtable_hook((uintptr_t)nfsmw__d3d9_vtbl,
                              NFSMW_D3D9_VT_ENDSCENE,
                              (void*)nfsmw__es_orig, 0);
        if (nfsmw__d3d9_rs_hooked &&
            nfsmw__d3d9_vtbl[NFSMW_D3D9_VT_RESET] ==
                (void*)&nfsmw__reset_detour)
            nfsmw_vtable_hook((uintptr_t)nfsmw__d3d9_vtbl,
                              NFSMW_D3D9_VT_RESET,
                              (void*)nfsmw__rs_orig, 0);
    }

    InterlockedExchange(&nfsmw__d3d9_pr_hooked, 0);
    InterlockedExchange(&nfsmw__d3d9_es_hooked, 0);
    InterlockedExchange(&nfsmw__d3d9_rs_hooked, 0);
    InterlockedExchange(&nfsmw__d3d9_done, 0);
    nfsmw__d3d9_vtbl = 0;
    nfsmw__d3d9_device = 0;
    InterlockedExchange(&nfsmw__d3d9_present_external, 0);
    InterlockedExchange(&nfsmw__d3d9_endscene_external, 0);
    InterlockedExchange(
        (volatile LONG*)&nfsmw__d3d9_endscene_heartbeat, 0);
    InterlockedExchange(
        (volatile LONG*)&nfsmw__d3d9_present_heartbeat, 0);
    InterlockedExchange(&nfsmw__d3d9_frame_owner, 0);
}

#ifdef __cplusplus
} /* extern "C" */

namespace nfsmw {
template <typename F>
inline void on_endscene(F &&fn) {
    static F held = (F&&)fn;
    nfsmw_d3d9_install([](void *d){ held(d); }, nullptr);
}
}  // namespace nfsmw
#endif

#endif /* NFSMW_SDK_D3D9_HOOKS_H */
