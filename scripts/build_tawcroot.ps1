<#
Builds Wayondroid's tawcroot (MIT) for arm64 with NestBox's patches and stages it
as app/src/main/jniLibs/arm64-v8a/libtawcroot.so. Windows counterpart of
build_tawcroot.sh: same sources, same flags, but drives the NDK's Windows clang
directly instead of going through bash.

Patches applied to the source tree first:
  scripts/patch_tawcroot.py            hide dead entries from a guest's own fd listing
  scripts/binder/binder-fda-close.patch close a buffer's fd-array fds on BC_FREE_BUFFER

Usage: scripts/build_tawcroot.ps1 -Source <wayondroid-dir> -Ndk <ndk-dir> [-Stage]
#>
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Ndk,
    [switch]$Stage,
    [switch]$Binderd
)

$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$src = Join-Path $Source "tawcroot"
$bin = Join-Path $Ndk "toolchains\llvm\prebuilt\windows-x86_64\bin"
$out = Join-Path $here "..\build\tawcroot-aarch64"
$obj = Join-Path $out "obj"
New-Item -ItemType Directory -Force -Path $obj | Out-Null

$fdSrc = Join-Path $src "src\syscalls_fd.c"
if (-not (Select-String -Path $fdSrc -Pattern "nb_drop_dead_fds" -Quiet)) {
    python -I (Join-Path $here "patch_tawcroot.py") $fdSrc
}
$binderSrc = Join-Path $src "src\binder.c"
if (-not (Select-String -Path $binderSrc -Pattern "pending_release" -Quiet)) {
    git apply --unsafe-paths -p1 --directory=$src (Join-Path $here "binder\binder-fda-close.patch")
    if ($LASTEXITCODE -ne 0) { throw "could not apply binder-fda-close.patch" }
}

$cc = Join-Path $bin "clang.exe"
$target = "--target=aarch64-linux-android29"

# Handler stack budget and outline atomics: see tawcroot/include/stack_budget.h
# and build.sh's note on __aarch64_cas4_* under -nostdlib.
$cflags = @(
    $target, "-O2", "-fno-strict-aliasing", "-fno-stack-protector",
    "-fvisibility=hidden", "-fno-exceptions", "-fno-asynchronous-unwind-tables",
    "-ffreestanding", "-Wall", "-Wextra", "-Werror", "-Wframe-larger-than=1024",
    "-mno-outline-atomics", "-I$(Join-Path $src 'include')"
)

$sources = @(
    "sysv_sem", "sysv_shm", "proc_tcp", "namespace", "cgroup", "mounts", "uts",
    "netemu", "blocking", "ports", "main", "io", "strings", "filter",
    "filter_build", "handler", "dispatch", "rescue", "path", "path_scratch",
    "path_fold", "path_orchestrate", "path_resolve", "pathcache", "fdpath",
    "linkobjs", "fastpath", "stats", "proc_rewrite", "proc_shadow", "identity",
    "syscalls_fs", "syscalls_fd", "gamepad", "binder", "owners", "linkstore",
    "dirent_filter", "syscalls_control", "chroot", "shm", "signal_shadow",
    "syscalls_socket", "usercopy", "loader_elf", "loader_map", "loader_stack",
    "loader_io_prod", "loader_exec", "proctitle", "exec_state", "exec_handler",
    "syscalls_exec", "supervisor"
)
$asm = @("aarch64_stub", "aarch64_loader_jump", "aarch64_fastpath")

$objs = @()
foreach ($s in $sources) {
    $o = Join-Path $obj "$s.o"
    & $cc @cflags -c (Join-Path $src "src\$s.c") -o $o
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $s" }
    $objs += $o
}
foreach ($s in $asm) {
    $o = Join-Path $obj "$s.o"
    & $cc @cflags -c (Join-Path $src "src\arch\$s.S") -o $o
    if ($LASTEXITCODE -ne 0) { throw "assemble failed: $s" }
    $objs += $o
}

# Non-PIE at a fixed base: the seccomp filter allowlists the raw-syscall return
# address as a constant. See docs/tawcroot/sigsys-handler.md.
$ldflags = @(
    $target, "-static", "-nostdlib", "-nostartfiles",
    "-Wl,--build-id=none", "-Wl,-z,noexecstack", "-Wl,-z,relro",
    "-Wl,--image-base=0x2000000000", "-Wl,-soname,libtawcroot.so"
)
$so = Join-Path $out "libtawcroot.so"
& $cc @ldflags @objs -o $so
if ($LASTEXITCODE -ne 0) { throw "link failed" }
& (Join-Path $bin "llvm-strip.exe") $so

$readelf = Join-Path $bin "llvm-readelf.exe"
if (-not ((& $readelf -h $so) -match "Type:\s+EXEC")) { throw "not ET_EXEC" }
if ((& $readelf -l $so) -match "INTERP") { throw "has PT_INTERP" }

if ($Stage) {
    $jni = Join-Path $here "..\app\src\main\jniLibs\arm64-v8a"
    New-Item -ItemType Directory -Force -Path $jni | Out-Null
    Copy-Item $so (Join-Path $jni "libtawcroot.so") -Force
}
Write-Output "built $so ($((Get-Item $so).Length) bytes)"

if ($Binderd) {
    $bflags = @(
        $target, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
        "-fPIE", "-pie", "-I$(Join-Path $src 'include')",
        "-Wl,-z,max-page-size=16384", "-Wl,--build-id=none"
    )
    $bso = Join-Path $out "libbinderd.so"
    & $cc @bflags (Join-Path $src "binderd\binderd.c") -o $bso
    if ($LASTEXITCODE -ne 0) { throw "binderd compile failed" }
    & (Join-Path $bin "llvm-strip.exe") $bso
    if ($Stage) { Copy-Item $bso (Join-Path $jni "libbinderd.so") -Force }
    Write-Output "built $bso ($((Get-Item $bso).Length) bytes)"
}
