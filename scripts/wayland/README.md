# NestBox touch-timestamp fix (vine_wl)

Wayondroid `a45f80b` `display/wayland/` sources with a NestBox fix for oversensitive
fling ("a light swipe sends the whole page flying").

## Cause
`ModernEngine.sendInput` forwards only normalized coordinates + action, no
timestamps. `wl_server.cpp` stamped `now_ms()` (guest arrival time) on every
`wl_touch` event. Socket batching/jitter compresses or stretches the apparent
gesture duration, so the guest's `VelocityTracker` computes a wrong fling
velocity and light swipes become full-page flings.

## Fix
`Server::inject` rebuilds a steady touch-sample cadence when the host sends no
timestamps: `down` at 0, each `motion` batch +one refresh period, `up` at the last
motion time. Fling velocity then depends on the last samples' displacement, the
same semantics as a real touchscreen. If a future host appends
`EVENT_MS DOWN_MS` to the touch line (`input_lines.cpp` parses them), those real
timestamps are used instead (mapped onto the guest clock at gesture start).

## Build
```
bash scripts/build_vine_wl.sh <wayondroid-a45f80b-source> <ndk>
```
Stages `libvine_wl.so` over the prebuilt. Rebuild the APK afterwards; the fix is
in the guest-side compositor, so no host/app change is required.
