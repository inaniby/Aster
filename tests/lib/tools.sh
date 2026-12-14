# tests/lib/tools.sh — the binutils this host actually has, resolved once.
#
# These suites name aarch64-linux-gnu-* directly, which is right on an x86 CI
# host with the cross toolchain installed. On a native AArch64 host (Termux on
# a phone, an ARM runner) the target *is* the host, so the plain names are the
# same tools for the same target — and the cross names do not exist. Resolve
# both spellings in one place:
#
#   . tests/lib/tools.sh
#   [ -n "$AST_READELF" ] || { echo 'SKIP: no readelf' >&2; exit 0; }
#   "$AST_READELF" -h out.elf | grep -q EXEC
#
# An empty AST_* means the tool is genuinely absent; a suite that needs it must
# say so rather than run an empty command.
AST_READELF=${AST_READELF:-$(command -v aarch64-linux-gnu-readelf 2>/dev/null || command -v readelf 2>/dev/null || command -v llvm-readelf 2>/dev/null || true)}
AST_OBJDUMP=${AST_OBJDUMP:-$(command -v aarch64-linux-gnu-objdump 2>/dev/null || command -v objdump 2>/dev/null || command -v llvm-objdump 2>/dev/null || true)}
AST_OBJCOPY=${AST_OBJCOPY:-$(command -v aarch64-linux-gnu-objcopy 2>/dev/null || command -v objcopy 2>/dev/null || command -v llvm-objcopy 2>/dev/null || true)}

# LLVM tools by their real name on this host. Some hosts ship only the
# versioned spelling (llvm-objdump-23, no unversioned symlink); suites that
# named llvm-objdump then got empty output with stderr swallowed and failed
# with a misleading assertion ("no ADRP", "leaf frame is ,") instead of
# running (2026-12-14 full CI: static, frame-size). Resolve unversioned
# first, then the newest versioned spelling present.
aster_llvm_tool() {
    _t=$1
    command -v "$_t" 2>/dev/null && return 0
    for _v in 23 22 21 20 19 18 17; do
        command -v "$_t-$_v" 2>/dev/null && return 0
    done
    return 0
}
AST_LLVM_OBJDUMP=${AST_LLVM_OBJDUMP:-$(aster_llvm_tool llvm-objdump)}
AST_LLVM_DWARFDUMP=${AST_LLVM_DWARFDUMP:-$(aster_llvm_tool llvm-dwarfdump)}
AST_LLVM_READELF=${AST_LLVM_READELF:-$(aster_llvm_tool llvm-readelf)}

# aster_hostcc_link OUT [ARGS...] — link a C twin, preferring -static.
#
# The suites link their C twins with -static because that is what makes a
# cross-built binary runnable under qemu-user. A native AArch64 toolchain
# (Termux on a phone) has no libc.a or crtbegin_static, and every twin here is
# integer-only, so a plain dynamic link is the same oracle. Call it as
#
#   aster_hostcc_link "$W/twin" -O2 tests/foo-twin.c || { echo ...; exit 1; }
#
# Note it adds -O2 itself; pass only the sources and any extra flags.
aster_hostcc_link() {
    _out=$1; shift
    "$HOSTCC" -O2 -static "$@" -o "$_out" >/dev/null 2>&1 && return 0
    "$HOSTCC" -O2 "$@" -o "$_out" >/dev/null 2>&1 && return 0
    return 1
}

# aster_can_dlopen_glibc_so — can this host load a shared object whose DT_NEEDED
# names a glibc soname (libc.so.6)?
#
# The e2e dlopen layers feed an Aster-built .so to the host loader. On Linux the
# loader resolves libc.so.6 by name. Android's bionic loader only provides
# libc.so, so the load aborts with
#   cannot find "libc.so.6" from verneed[0] in DT_NEEDED list
# — a host property, not something the shared object can be blamed for. Those
# layers skip on Android and run everywhere else.
aster_can_dlopen_glibc_so() {
    [ -z "${ANDROID_ROOT:-}" ] && [ ! -f /system/build.prop ]
}

# aster_can_dlopen_ie_tls — can a host loader give a dlopened library its
# initial-exec TLS block? bionic answers no: it insists the block is known
# before the object is loaded and fails the dlopen with
#   TLS symbol "..." in dlopened "..." using IE access model
# so the TLS dlopen witness skips on Android (the static and structural layers
# still run) and runs normally on Linux.
aster_can_dlopen_ie_tls() {
    [ -z "${ANDROID_ROOT:-}" ] && [ ! -f /system/build.prop ]
}
