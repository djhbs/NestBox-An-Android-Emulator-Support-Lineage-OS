# GPU server resource reclamation (vine_kumquat)

Fixes the VM dying with **GPU SERVER error** after a while.

## Root cause

`kumquat` is the host-side GPU server: the guest's gralloc/EGL/Vulkan calls are
forwarded to it over a unix socket, and it owns the real host allocations.

Wayondroid's server keeps every resource in one global map
(`KumquatGpu::resources`) and frees an entry **only** when the guest sends
`CTX_DETACH_RESOURCE`. Nothing is reclaimed when a connection goes away:
`Kumquat::run`'s `hung_up` branch just removes the socket from the wait context.

A guest process killed with `SIGKILL` never sends `CTX_DETACH_RESOURCE`, so its
color buffers, blob dmabufs and gfxstream context stay alive in the host forever.
`vine_lmkd` kills guest apps continuously (and Play-services style apps restart
themselves), so the leak compounds until `vkCreateImage` / `vkAllocateMemory`
fails:

```
Failed to create ColorBuffer  ->  GFXSTREAM_FATAL  ->  SIGABRT (134)
```

That is the "GPU SERVER error" popup. Note it is **graphics memory**, not file
descriptors: the fd soft limit is 32768 and the process dies at ~3000.

Upstream rutabaga_gfx does not have this bug — it owns resources per context
(`KumquatGpuContext`) and reclaims them in `Drop`. The shipped engine dropped that
ownership model.

## The fix

`reclaim-on-disconnect.patch` restores connection ownership without changing the
protocol:

- `KumquatGpuConnection` tracks the context ids it created (`contexts: Set<u32>`).
- On EOF / error / `EPOLLHUP`, `KumquatGpu::drop_connection()` detaches and unrefs
  every resource whose `attached_contexts` no longer intersect any live context,
  then destroys those contexts.
- Buffers that are still shared with another live context (or with the guest's
  gralloc lifetime sockets) are left alone, so nothing is freed while in use.

Each teardown logs one line to the engine log
(`<vm>/guest/rootless/logs/vine_kumquat.log`):

```
kumquat: reclaimed connection (contexts=1, freed=20, resources_left=371)
```

## Build

```
bash scripts/build_vine_kumquat.sh <rutabaga-checkout> <ndk-r27c+> <gfxstream-lib-dir>
```

Applies Wayondroid patches 01-07 to the pinned rutabaga commit, then this patch,
and stages `app/src/main/jniLibs/arm64-v8a/libvine_kumquat.so`. Rebuild the APK
afterwards. `libgfxstream_backend.so` must be the one shipped with the engine —
the imported symbol set has to match exactly (`stream_renderer_*` plus
`tawc_gfxstream_lookup_ahb`).

## Verification (Redmi K80 Pro / HyperOS 4, Machine 1 Android 13)

- Host logcat now shows, immediately after `kill -9` of a guest app:
  `Destroyed VkDevice` + `Destroyed VkInstance for application:'com.yy.huanju'`.
  Before the patch the context survived the kill.
- Guest app launch → `kill -9` → relaunch cycles no longer grow the host's
  distinct dmabuf count monotonically; Hello keeps rendering and audio keeps
  playing across cycles.

## Not fixed here (separate, pre-existing)

The guest's gralloc buffers are freed when every guest copy of their lifetime
socket is closed. Some buffers (notably full-screen 720x1600x4 ≈ 4.7 MiB ones)
stay referenced by the guest's compositor across app restarts, so the host keeps
them. That is guest-side lifetime management, not host reclamation.
