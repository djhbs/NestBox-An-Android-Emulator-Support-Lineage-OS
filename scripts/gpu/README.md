# GPU server resource reclamation (vine_kumquat)

Fixes the VM dying with **GPU SERVER error** after a while.

## Root causes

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

Tracking resources in the host map exposed a second leak. When gfxstream exports
a guest Vulkan memory blob, `vkGetMemoryAndroidHardwareBufferANDROID` returns an
AHB reference that gfxstream never releases. Removing the resource from
`KumquatGpu::resources` therefore reclaims the Rust entry and its gfxstream
objects, but the AHB reference still keeps the backing dmabuf alive.

The two AHB paths have different ownership:

- A blob backed by a gfxstream ColorBuffer returns the ColorBuffer's own AHB.
  `VkEmulation::freeExternalMemoryLocked` releases that reference, so kumquat
  must not release it a second time.
- A pure guest Vulkan memory blob has no ColorBuffer owner. Its reference from
  `vkGetMemoryAndroidHardwareBufferANDROID` must be released when the blob
  resource reaches zero contexts.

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

`release-exported-ahb.patch` fixes the AHB reference leak:

- The AHB export hook now receives the gfxstream resource id.
- It queries `tawc_gfxstream_lookup_ahb(resource_id)` to distinguish a
  ColorBuffer-owned AHB from a guest Vulkan memory blob. The lookup's temporary
  reference is released immediately.
- Pure blob exports are recorded by resource id and passed to
  `AHardwareBuffer_release` on `CTX_DETACH_RESOURCE`, context teardown, and
  connection teardown.
- Resources now retain their kind (3D, blob, or gralloc), and resources attached
  during creation are marked immediately so a later context teardown can find
  them.

`wayondroid-kumquat-main.patch` makes the build reproducible from upstream
rutabaga: it installs Wayondroid's AHB-socket server entry point before the
release patch updates its callback signature.

## Build

```
bash scripts/build_vine_kumquat.sh <rutabaga-checkout> <ndk-r27c+> <gfxstream-lib-dir>
```

The script resets its build worktree to the pinned rutabaga commit, applies
Wayondroid patches 01-07, then the three patches in `scripts/gpu/`, and stages
`app/src/main/jniLibs/arm64-v8a/libvine_kumquat.so`. Rebuild the APK afterwards.
`libgfxstream_backend.so` must be the one shipped with the engine — the imported
symbol set has to match exactly (`stream_renderer_*` plus
`tawc_gfxstream_lookup_ahb`).

## Verification (Redmi K80 Pro / HyperOS 4, Machine 1 Android 13)

- With only `reclaim-on-disconnect.patch`, five VM start/stop cycles kept
  `resources_left` stable. That validates the Rust resource map, but is not
  sufficient by itself: dmabuf inodes could still grow.
- Before the AHB fix, repeated Hello app cycles on one VM grew kumquat's dmabuf
  set monotonically: `406 inodes / 134.6 MB` → `466 / 147.8 MB` →
  `530 / 165.1 MB`. Stopping the VM released all of them, proving the retained
  references belonged to the VM's GPU server rather than the phone compositor.
- With the AHB fix, seven Hello launch/stop cycles stayed between 200 and 206
  inodes. A two-minute continuous run moved `270 → 276 → 282` inodes and then
  stayed at 282. Stopping the VM returned kumquat to `204 inodes / 74.5 MB`.
- The final build measured a `208 inode / 76.1 MB` baseline, `202 inodes /
  77.2 MB` after two Hello cycles, and `200 inodes / 73.2 MB` after the first
  Huaxuan cycle. No new `GFXSTREAM_FATAL` or SIGABRT (134) occurred and kumquat
  stayed alive. The temporary counters used for that measurement are not
  included in the committed patches.
- A longer diagnostic run separated the remaining lifetimes. After 12 repeated
  Huaxuan launch/`force-stop` cycles, blob resources stopped growing at 73 and
  tracked AHB exports stopped at 62 from cycle 6 onward. Every Huaxuan GPU
  connection reclaimed all resources it created (`leaked_by_creator=0`).
- The only monotonic growth in that forced-stop test was `gralloc` resources
  held through guest lifetime sockets (about two resources and four small
  dmabuf inodes per cycle, with total size nearly unchanged). Those belong to a
  persistent guest graphics service, not to the guest Vulkan memory blob path
  fixed above.

## Not fixed here (separate, pre-existing)

The guest's gralloc buffers are freed when every guest copy of their lifetime
socket is closed. Some buffers (notably full-screen 720x1600x4 ≈ 4.7 MiB ones)
stay referenced by the guest's compositor across app restarts, so the host keeps
them. Repeated artificial `force-stop` cycles can also leave small gralloc
resources referenced by a persistent guest service. That is guest-side lifetime
management, not host resource-map or AHB reclamation; the host cannot free these
buffers without violating the gralloc lifetime contract.
