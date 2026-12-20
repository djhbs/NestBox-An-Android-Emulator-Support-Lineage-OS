# Binder fd-array leak (tawcroot)

Fixes the VM dying with **GPU SERVER error** after a few minutes of use.

This is a second, independent leak from the one in `../gpu/README.md`. That one
leaks *graphics memory* in `vine_kumquat`; this one leaks *file descriptors* in
the guest, and it is the one that actually reaches a limit.

## Symptom

`android.hardware.graphics.composer@2.1-service` climbs by ~47 fds per second
while anything is animating, and is flat when the screen is static. At 32768
(`RLIMIT_NOFILE`) HyperOS' `MiuiSentinelMemoryManager` kills it as `FD_LEAK`;
SurfaceFlinger then loses the composer, gfxstream cannot allocate a ColorBuffer,
and the GPU server aborts:

```
failed to dup fence 53            (libui, EMFILE)
Failed to allocate ColorBuffer with Vulkan backing
GFXSTREAM_FATAL  ->  GPU server exited (134)
```

The fd histogram is a dead giveaway — two anon inodes growing in lockstep, one
`sync_file` plus the `eventfd` the kernel puts behind it:

```
8426 anon_inode:sync_file
8426 anon_inode:[eventfd]
  24 /memfd:gralloc (deleted)      <- stable
```

## Root cause

tawcroot emulates `/dev/binder` with a unix socket to `binderd` plus a shared
memfd (`src/binder.c`). Fds ride along in `SCM_RIGHTS` and `write_read()` patches
them into the receive buffer at the offsets `binderd` reports.

HIDL passes a `native_handle` as a `BINDER_TYPE_PTR` buffer plus a
`BINDER_TYPE_FDA` (fd array) that points into it. The composer's
`setClientTarget` / `presentDisplay` carries acquire and present fences this way.

The kernel closes an fd-array's fds in `binder_transaction_buffer_release()`
when userspace issues `BC_FREE_BUFFER` — see `BINDER_TYPE_FDA` in
`drivers/android/binder.c`:

```c
case BINDER_TYPE_FDA:
        ...
        binder_deferred_fd_close(fd);
```

That is deliberate: libbinder clones the handle (`native_handle_clone`) and
never closes the originals, because the driver owns them. `BINDER_TYPE_FD` is
the opposite case and *is* closed by userspace (`Parcel::closeFileDescriptors`),
which is why the kernel explicitly does nothing for it.

The shim implemented neither half. `BC_FREE_BUFFER` was forwarded to `binderd`
(which frees its own bookkeeping) and the fixup fds were simply forgotten, so
every frame left two fences open in the guest forever.

Measured on a Redmi K80 Pro, 8 seconds of scrolling:

```
received via SCM_RIGHTS: 266    closed: 0    fd count: +266
```

Every one of the surviving fds was an fd-array fence; the plain-fd path was
already balanced.

## The fix

`binder-fda-close.patch` gives the shim the driver's ownership rule:

- `track_reply_fds()` walks the `BR_TRANSACTION` / `BR_REPLY` stream after the
  fixups land, finds each `BINDER_TYPE_FDA`, resolves its parent
  `BINDER_TYPE_PTR`, and records `(buffer offset, fd)` in a fixed table.
- `BC_FREE_BUFFER` closes exactly the fds recorded for that buffer.
- Closing the binder fd releases everything still outstanding for it.
- The table is reset when the pid changes, the same fork rule the binder and
  thread tables already use.

Plain `BINDER_TYPE_FD` is deliberately left alone — closing it would double-close
a descriptor libbinder has already closed or handed to the app.

No wire-protocol change: `binderd` is untouched, so the patch can ship on its own.
The table is 4096 entries (~40 KB of BSS), sized well above the ~10 buffers a
guest can have in flight.

## Result

Same device, same room, same scroll test:

| | before | after |
|---|---|---|
| composer fds at idle | 1808 | 142 |
| growth while scrolling | ~47/s | 0 |
| sync_file at idle | 859 | 3 |

28 consecutive flings and a live voice room held the count flat.

## Building

`scripts/build_tawcroot.sh` needs a bash toolchain; on Windows use
`scripts/build_tawcroot.ps1`, which drives the same NDK clang directly. Then
repack the APK with the new `libtawcroot.so`.

## Verifying

```sh
# guest composer pid (host ps shows guest processes too)
adb shell 'ps -A -o PID,NAME | grep composer'
# fd count must stay flat while the guest animates
adb shell 'run-as app.nbox sh -c "ls /proc/<pid>/fd | wc -l"'
```

A leak shows up as `anon_inode:sync_file` and `anon_inode:[eventfd]` growing in
pairs; `strace -f -e trace=recvmsg,close -p <pid>` shows fds arriving over
`SCM_RIGHTS` with no matching close.
