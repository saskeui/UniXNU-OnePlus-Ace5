"""Generate Ace 5 patches from the pinned Vermeer integration, not Redmi binaries."""
from ios16_sources import source_path
import argparse
import shutil
import subprocess
import sys
import runpy
import re
import json
import difflib
import tempfile
from pathlib import Path
from ios16_display import native_display_patch
from ios16_terminal import terminal_sources, debug_trust_source

def edit(path, old, new, count=1):
    text = path.read_text(errors='surrogateescape')
    if text.count(old) != count:
        raise RuntimeError(f'Source drift: {path.name}: {old!r}: {text.count(old)} != {count}')
    path.write_text(text.replace(old, new), errors='surrogateescape')


def emit_aks_quiet_patch(profile: Path):
    target = 'iokit/Kernel/arm/SweetKeyStore.cpp'
    with tempfile.TemporaryDirectory(prefix='giulia-aks-') as temp:
        work = Path(temp)
        subprocess.run(['git', '-C', temp, 'init', '-q'], check=True)
        for patch in sorted(profile.glob('*.patch')):
            if int(patch.name[:4]) >= 79:
                continue
            subprocess.run(['git', '-C', temp, 'apply', '--whitespace=nowarn',
                            '--include=' + target, str(patch.resolve())],
                           check=True, capture_output=True)
        old = (work / target).read_text(errors='surrogateescape')
    new = old
    def rep_aks(s, before, after):
        if s.count(before) != 1:
            raise RuntimeError(f'SweetKeyStore drift: {before!r}')
        return s.replace(before, after)
    new = rep_aks(new, '#include <sys/proc.h>\n',
                  '#include <sys/proc.h>\n#include <pexpert/pexpert.h>\n\n'
                  'static bool sweet_aks_verbose;\nstatic uint32_t sweet_aks_err_logged;\n')
    new = rep_aks(new, '\tsetProperty(kIOUserClientClassKey, "AppleKeyStoreUserClient");\n',
                  '\tint aks_log = 0;\n'
                  '\tPE_parse_boot_argn("sweet_aks_log", &aks_log, sizeof(aks_log));\n'
                  '\tsweet_aks_verbose = (aks_log == 1);\n'
                  '\tsetProperty(kIOUserClientClassKey, "AppleKeyStoreUserClient");\n')
    new = rep_aks(new,
                  '\tchar name[32];\n'
                  '\tproc_selfname(name, sizeof(name));\n'
                  '\tIOLog("SWEET AKS: %s sel %u arg0 %llu in %u/%u out %u/%u -> 0x%x\\n", name, selector,\n'
                  '\t    arg0, in_scalars, in_struct, out_scalars, out_struct, ret);\n',
                  '\tif (sweet_aks_verbose ||\n'
                  '\t    (ret != kIOReturnSuccess && __atomic_fetch_add(&sweet_aks_err_logged, 1, __ATOMIC_RELAXED) < 32)) {\n'
                  '\t\tchar name[32];\n'
                  '\t\tproc_selfname(name, sizeof(name));\n'
                  '\t\tIOLog("SWEET AKS: %s sel %u arg0 %llu in %u/%u out %u/%u -> 0x%x\\n", name, selector,\n'
                  '\t\t    arg0, in_scalars, in_struct, out_scalars, out_struct, ret);\n'
                  '\t}\n')
    diff = ''.join(difflib.unified_diff(old.splitlines(True), new.splitlines(True),
                                        fromfile='a/' + target, tofile='b/' + target))
    (profile / '0079-giulia-aks-quiet-log.patch').write_text(diff, errors='surrogateescape')


def emit_smp_poc_patch(profile: Path, repo: Path, has_gpu: bool):
    src = (repo / 'ios16/0087-giulia-smp-gicv4-poc.patch').read_text(errors='surrogateescape')
    if not has_gpu:
        # Adapt pe_fiq.c hunks when 0085-giulia-gunyah-irq.patch is not included.
        old_h1 = (
            '@@ -82,16 +91,17 @@ find_gicr_pe_base()\n'
            ' void\n'
            ' pe_init_fiq()\n'
            ' {\n'
            '-#if defined(ARM64_BOARD_CONFIG_SWEET) && HAS_GIC_V3\n'
            '-\tgiulia_gpu_gunyah_irq_controller_changed();\n'
            '-#endif\n'
            ' \tint error;\n'
            ' \tDTEntry entry;\n'
            '+\tint boot_init = (gicd_base == 0);\n'
            ' \n'
            ' \t// gicd_base is 0x0 only before it\'s initialized by the boot processor.\n'
            ' \t// Avoid calling SecureDT* routines on secondary processors to avoid\n'
            ' \t// race conditions because they are not thread-safe.\n'
            '-\tif (!gicd_base) {\n'
            '+\tif (boot_init) {\n'
            '+#if defined(ARM64_BOARD_CONFIG_SWEET) && HAS_GIC_V3\n'
            '+\t\tgiulia_gpu_gunyah_irq_controller_changed();\n'
            '+#endif\n'
            ' \t\t// Find GIC DT node\n'
            ' \t\terror = SecureDTLookupEntry(NULL, "/arm-io/gic", &entry);\n'
            ' \t\tif (error != kSuccess) {\n'
        )
        new_h1 = (
            '@@ -76,13 +85,14 @@ find_gicr_pe_base()\n'
            ' void\n'
            ' pe_init_fiq()\n'
            ' {\n'
            ' \tint error;\n'
            ' \tDTEntry entry;\n'
            '+\tint boot_init = (gicd_base == 0);\n'
            ' \n'
            ' \t// gicd_base is 0x0 only before it\'s initialized by the boot processor.\n'
            ' \t// Avoid calling SecureDT* routines on secondary processors to avoid\n'
            ' \t// race conditions because they are not thread-safe.\n'
            '-\tif (!gicd_base) {\n'
            '+\tif (boot_init) {\n'
            ' \t\t// Find GIC DT node\n'
            ' \t\terror = SecureDTLookupEntry(NULL, "/arm-io/gic", &entry);\n'
            ' \t\tif (error != kSuccess) {\n'
        )
        old_h2 = (
            '@@ -216,16 +226,20 @@ pe_init_fiq()\n'
            ' \t__builtin_arm_wsr64("ICC_CTLR_EL1", icc_ctlr);\n'
            ' \n'
            ' #if defined(SWEET)\n'
            '-\t// ABL leaves only ARE_NS set; Linux writes ARE_NS | EnableGrp1A | EnableGrp1\n'
            '-\tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
            '-\tgicd_ctlr |= GICD_CTLR_ARE_NS | GICD_CTLR_ENABLEGRP1A | GICD_CTLR_ENABLEGRP1;\n'
            '-\tgicd_write32(GICD_CTLR, gicd_ctlr);\n'
            '-\twhile (gicd_read32(GICD_CTLR) & GICD_CTLR_RWP) {\n'
            '-\t\t;\n'
            '+\tif (boot_init) {\n'
            '+\t\t// ABL leaves only ARE_NS set; Linux writes ARE_NS | EnableGrp1A | EnableGrp1\n'
            '+\t\tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
            '+\t\tgicd_ctlr |= GICD_CTLR_ARE_NS | GICD_CTLR_ENABLEGRP1A | GICD_CTLR_ENABLEGRP1;\n'
            '+\t\tgicd_write32(GICD_CTLR, gicd_ctlr);\n'
            '+\t\twhile (gicd_read32(GICD_CTLR) & GICD_CTLR_RWP) {\n'
            '+\t\t\t;\n'
            '+\t\t}\n'
            ' \t}\n'
            ' \t__builtin_arm_wsr64("ICC_IGRPEN1_EL1", 1);\n'
            ' \t__builtin_arm_isb(ISB_SY);\n'
            '-\tgiulia_gunyah_gic_initialized = 1;\n'
            '+\tif (boot_init) {\n'
            '+\t\tgiulia_gunyah_gic_initialized = 1;\n'
            '+\t}\n'
            ' #else\n'
            ' \t// Enable the forwarding of the vtimer interrupt\n'
            ' \tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
        )
        new_h2 = (
            '@@ -207,15 +216,17 @@ pe_init_fiq()\n'
            ' \t__builtin_arm_wsr64("ICC_CTLR_EL1", icc_ctlr);\n'
            ' \n'
            ' #if defined(SWEET)\n'
            '-\t// ABL leaves only ARE_NS set; Linux writes ARE_NS | EnableGrp1A | EnableGrp1\n'
            '-\tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
            '-\tgicd_ctlr |= GICD_CTLR_ARE_NS | GICD_CTLR_ENABLEGRP1A | GICD_CTLR_ENABLEGRP1;\n'
            '-\tgicd_write32(GICD_CTLR, gicd_ctlr);\n'
            '-\twhile (gicd_read32(GICD_CTLR) & GICD_CTLR_RWP) {\n'
            '-\t\t;\n'
            '+\tif (boot_init) {\n'
            '+\t\t// ABL leaves only ARE_NS set; Linux writes ARE_NS | EnableGrp1A | EnableGrp1\n'
            '+\t\tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
            '+\t\tgicd_ctlr |= GICD_CTLR_ARE_NS | GICD_CTLR_ENABLEGRP1A | GICD_CTLR_ENABLEGRP1;\n'
            '+\t\tgicd_write32(GICD_CTLR, gicd_ctlr);\n'
            '+\t\twhile (gicd_read32(GICD_CTLR) & GICD_CTLR_RWP) {\n'
            '+\t\t\t;\n'
            '+\t\t}\n'
            ' \t}\n'
            ' \t__builtin_arm_wsr64("ICC_IGRPEN1_EL1", 1);\n'
            ' \t__builtin_arm_isb(ISB_SY);\n'
            ' #else\n'
            ' \t// Enable the forwarding of the vtimer interrupt\n'
            ' \tuint32_t gicd_ctlr = gicd_read32(GICD_CTLR);\n'
        )
        if src.count(old_h1) != 1 or src.count(old_h2) != 1:
            raise RuntimeError('0087 pe_fiq.c non-gpu adaptation drift')
        src = src.replace(old_h1, new_h1).replace(old_h2, new_h2)
    (profile / '0087-giulia-smp-gicv4-poc.patch').write_text(src, errors='surrogateescape')


def emit_cpufreq_patch(profile: Path, repo: Path, has_gui: bool = False):
    from ios16_sources import kernel_source
    patch = (
        '--- a/bsd/conf/files\n+++ b/bsd/conf/files\n'
        '@@ -104,6 +104,7 @@\n'
        ' bsd/dev/random/randomdev.c\t\tstandard\n'
        ' \n'
        ' bsd/dev/vermeer_ufs_ios.c\t\t\tstandard\n'
        '+bsd/dev/giulia_platform_cpufreq.c\t\tstandard\n'
        ' bsd/dev/vermeer_ios_bootstrap.c\t\tstandard\n'
        ' bsd/dev/vermeer_debug.c\t\t\tstandard\n'
        ' bsd/dev/vermeer_usb_debug.c\t\tstandard\n'
        '--- a/bsd/kern/bsd_init.c\n+++ b/bsd/kern/bsd_init.c\n'
        '@@ -1107,5 +1107,9 @@\n'
        ' #endif\n'
        ' \n'
        '+#if defined(ARM64_BOARD_CONFIG_SWEET)\n'
        '+\textern void giulia_cpufreq_init(void);\n'
        '+\tgiulia_cpufreq_init();\n'
        '+#endif\n'
        ' \tload_init_program(p);\n'
        ' \tlock_trace = 1;\n'
        ' }\n'
    )
    for name in ('giulia_platform_thermal.h', 'giulia_idle_power.h',
                 'giulia_platform_cpufreq.h', 'giulia_platform_cpufreq.c'):
        data = kernel_source((repo / 'ios16/platform' / name).read_text())
        if name == 'giulia_platform_cpufreq.c':
            data = f'#define GIULIA_HAS_DISPLAY_POWER {1 if has_gui else 0}\n' + data
        patch += ''.join(difflib.unified_diff([], data.splitlines(True),
                                              fromfile='/dev/null', tofile='b/bsd/dev/' + name))
    (profile / '0092-giulia-cpufreq.patch').write_text(patch, encoding='utf-8', newline='\n')


def emit_battery_patch(profile: Path, repo: Path):
    from ios16_sources import kernel_source
    patch = (
        '--- a/iokit/conf/files.arm64\n+++ b/iokit/conf/files.arm64\n'
        '@@ -9,5 +9,6 @@\n'
        ' # SWEET device-tree platform (empty translation unit on other boards)\n'
        ' iokit/Kernel/arm/SweetPlatformExpert.cpp                         optional iokitcpp\n'
        ' \n'
        ' iokit/Kernel/arm/SweetCPU.cpp                                    optional iokitcpp\n'
        '+iokit/Kernel/arm/GiuliaBatteryPowerSource.cpp                    optional iokitcpp\n'
        ' iokit/Kernel/arm/SweetEntitlements.cpp                           optional iokitcpp\n'
        '--- a/iokit/KernelConfigTables.cpp\n+++ b/iokit/KernelConfigTables.cpp\n'
        '@@ -47,5 +47,15 @@\n'
        '     "     \'IONameMatch\'     = \'qcom,kryo\';"\n'
        '     "     \'IOProbeScore\'    = 10000:32;"\n'
        '     "   },"\n'
        '+    "   {"\n'
        '+    "     \'IOClass\'         = GiuliaBatteryPowerSource;"\n'
        '+    "     \'IOProviderClass\' = IOResources;"\n'
        '+    "     \'IOMatchCategory\' = GiuliaBatteryPowerSource;"\n'
        '+    "   },"\n'
        '+    "   {"\n'
        '+    "     \'IOClass\'         = GiuliaVPU;"\n'
        '+    "     \'IOProviderClass\' = IOResources;"\n'
        '+    "     \'IOMatchCategory\' = GiuliaVPU;"\n'
        '+    "   },"\n'
        '     "   {"\n'
        '     "     \'IOClass\'         = AppleKeyStore;"\n'
    )
    for name in ('giulia_battery.h', 'GiuliaBatteryPowerSource.cpp'):
        data = kernel_source((repo / 'ios16/platform' / name).read_text())
        patch += ''.join(difflib.unified_diff([], data.splitlines(True),
                                              fromfile='/dev/null', tofile='b/iokit/Kernel/arm/' + name))
    (profile / '0093-giulia-battery.patch').write_text(patch, encoding='utf-8', newline='\n')


def emit_xcode26_iorpc_patch(profile: Path):
    """Backport IORPC::kernelContent for Xcode 26 iig when building XNU 13.5."""
    hunk = (
        "@@ -222,6 +222,9 @@\n"
        " struct IORPC {\n"
        " \tIORPCMessageMach * message;\n"
        " \tIORPCMessageMach * reply;\n"
        " \tuint32_t           sendSize;\n"
        " \tuint32_t           replySize;\n"
        "+#if KERNEL\n"
        "+\tIORPCMessage     * kernelContent;\n"
        "+#endif /* KERNEL */\n"
        " };\n"
    )
    patch_text = (
        "--- a/iokit/DriverKit/IORPC.h\n"
        "+++ b/iokit/DriverKit/IORPC.h\n"
        + hunk
        + "--- a/iokit/IOKit/IORPC.h\n"
        + "+++ b/iokit/IOKit/IORPC.h\n"
        + hunk
    )
    (profile / '0095-giulia-xcode26-iorpc.patch').write_text(patch_text, encoding='utf-8', newline='\n')


def emit_xcode26_headerpad_patch(profile: Path):
    """Expand Mach-O headerpad from 0x152 to 0x400 (1024 B) so Xcode 26 ld-prime leaves room for 4+ firmware segments."""
    patch_text = (
        "--- a/makedefs/MakeInc.def\n"
        "+++ b/makedefs/MakeInc.def\n"
        "@@ -638,6 +638,6 @@ LDFLAGS_KERNEL_GEN = \\\n"
        " \t-Wl,-new_linker \\\n"
        " \t-Wl,-pagezero_size,0x0 \\\n"
        " \t-Wl,-version_load_command \\\n"
        " \t-Wl,-function_starts \\\n"
        "-\t-Wl,-headerpad,152\n"
        "+\t-Wl,-headerpad,400\n"
        " \n"
    )
    (profile / '0096-giulia-xcode26-headerpad.patch').write_text(patch_text, encoding='utf-8', newline='\n')


def emit_sandbox_ext_patch(profile: Path, repo: Path):
    """Emit 0094-giulia-sandbox-ext.patch when 0050-sweet-sandbox-policy.patch is present."""
    if not (profile / '0050-sweet-sandbox-policy.patch').is_file():
        return
    from ios16_sources import kernel_source
    target = 'bsd/kern/sweet_amfi.c'
    with tempfile.TemporaryDirectory(prefix='giulia-sandbox-') as temp:
        work = Path(temp)
        subprocess.run(['git', '-C', temp, 'init', '-q'], check=True)
        for patch in sorted(profile.glob('*.patch')):
            if int(patch.name[:4]) >= 94:
                continue
            subprocess.run(['git', '-C', temp, 'apply', '--whitespace=nowarn',
                            '--include=' + target, str(patch.resolve())],
                           check=True, capture_output=True)
        old = (work / target).read_text(errors='surrogateescape')
    new = old

    def rep_sb(s, before, after):
        if s.count(before) != 1:
            raise RuntimeError(f'sweet_amfi.c sandbox drift: {before!r}')
        return s.replace(before, after)

    new = rep_sb(
        new,
        '#include <security/mac_policy.h>\n',
        '#include <security/mac_policy.h>\n'
        '#include <kern/locks.h>\n'
        '#include <sys/random.h>\n'
        '#include "giulia_sandbox_ext.h"\n',
    )

    old_syscall = (
        'static int\n'
        'sweet_sandbox_syscall(struct proc *p, int call, __unused user_addr_t arg)\n'
        '{\n'
        '\tif (call >= 0 && call < 64 && !(sweet_sandbox_seen & (1ULL << call))) {\n'
        '\t\tsweet_sandbox_seen |= 1ULL << call;\n'
        '\t\tchar name[32];\n'
        '\t\tproc_name(proc_pid(p), name, sizeof(name));\n'
        '\t\tprintf("SWEET Sandbox: %s op %d\\n", name, call);\n'
        '\t}\n'
        '\tswitch (call) {\n'
        '\tcase 4:         /* container path (audit token / pid) */\n'
        '\tcase 5:         /* extension issue */\n'
        '\tcase 6:         /* extension consume */\n'
        '\tcase 0x43:      /* container expected */\n'
        '\t\treturn ENOENT;\n'
        '\tdefault:\n'
        '\t\treturn 0;\n'
        '\t}\n'
        '}\n'
    )

    new_syscall = (
        'static LCK_GRP_DECLARE(sweet_sandbox_lck_grp, "sweet-sandbox");\n'
        'static LCK_MTX_DECLARE(sweet_sandbox_lock, &sweet_sandbox_lck_grp);\n'
        'static struct gsb_state sweet_sandbox_state;\n'
        '\n'
        'static int\n'
        'sweet_sandbox_errno(int rc)\n'
        '{\n'
        '\tswitch (rc) {\n'
        '\tcase GSB_OK:            return 0;\n'
        '\tcase GSB_E_NOENT:       return ENOENT;\n'
        '\tcase GSB_E_PERM:        return EPERM;\n'
        '\tcase GSB_E_NOMEM:       return ENOMEM;\n'
        '\tcase GSB_E_NOSPC:       return ENOSPC;\n'
        '\tcase GSB_E_NAMETOOLONG: return ENAMETOOLONG;\n'
        '\tdefault:                return EINVAL;\n'
        '\t}\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_container_get(user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_container_get_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tif (uargs.pid <= 0 || uargs.pid > 0x7fffffffLL ||\n'
        '\t    uargs.buf == 0 || uargs.bufsize == 0) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tchar path_buf[GSB_PATH_MAX];\n'
        '\tsize_t path_len = 0;\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_container_get(&sweet_sandbox_state, (int32_t)uargs.pid,\n'
        '\t    (uint32_t)uargs.pidversion, uargs.has_pidver != 0 ? 1 : 0,\n'
        '\t    path_buf, sizeof(path_buf), &path_len);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\tif (rc != GSB_OK) {\n'
        '\t\treturn sweet_sandbox_errno(rc);\n'
        '\t}\n'
        '\tif (uargs.bufsize < (uint64_t)(path_len + 1u)) {\n'
        '\t\treturn ENOSPC;\n'
        '\t}\n'
        '\treturn copyout(path_buf, (user_addr_t)uargs.buf, path_len + 1u);\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_container_set(user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_container_set_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tif (uargs.pid == 0 || uargs.pid > 0x7fffffffULL || uargs.pidversion > 0xffffffffULL) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tchar path_buf[GSB_PATH_MAX];\n'
        '\tconst char *path_ptr = NULL;\n'
        '\tif (uargs.path != 0) {\n'
        '\t\tsize_t copied = 0;\n'
        '\t\terr = copyinstr((user_addr_t)uargs.path, path_buf, sizeof(path_buf), &copied);\n'
        '\t\tif (err != 0) {\n'
        '\t\t\treturn err;\n'
        '\t\t}\n'
        '\t\tpath_ptr = path_buf;\n'
        '\t}\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_container_set(&sweet_sandbox_state, (int32_t)uargs.pid,\n'
        '\t    (uint32_t)uargs.pidversion, path_ptr);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\treturn sweet_sandbox_errno(rc);\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_issue(user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_issue_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tif (uargs.ext_class == 0 || uargs.token_out == 0 ||\n'
        '\t    uargs.ext_type > GSB_TYPE_MAX || uargs.flags > 0xffffffffULL) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tif ((uargs.flags & GSB_FLAG_PID) != 0ULL &&\n'
        '\t    (uargs.target_pid <= 0 || uargs.target_pid > 0x7fffffffLL)) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tif ((uargs.flags & GSB_FLAG_PIDVER) != 0ULL &&\n'
        '\t    uargs.target_pidversion > 0xffffffffULL) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tchar ext_class[GSB_CLASS_MAX];\n'
        '\tsize_t copied = 0;\n'
        '\terr = copyinstr((user_addr_t)uargs.ext_class, ext_class, sizeof(ext_class), &copied);\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tchar data_buf[GSB_PATH_MAX];\n'
        '\tdata_buf[0] = \'\\0\';\n'
        '\tconst char *data_ptr = NULL;\n'
        '\tif (uargs.data != 0) {\n'
        '\t\terr = copyinstr((user_addr_t)uargs.data, data_buf, sizeof(data_buf), &copied);\n'
        '\t\tif (err != 0) {\n'
        '\t\t\treturn err;\n'
        '\t\t}\n'
        '\t\tdata_ptr = data_buf;\n'
        '\t}\n'
        '\tstruct gsb_issue_req req;\n'
        '\treq.ext_class = ext_class;\n'
        '\treq.data = data_ptr;\n'
        '\treq.ext_type = (uint32_t)uargs.ext_type;\n'
        '\treq.flags = (uint32_t)uargs.flags;\n'
        '\treq.target_pid = (int32_t)uargs.target_pid;\n'
        '\treq.target_pidversion = (uint32_t)uargs.target_pidversion;\n'
        '\n'
        '\tchar tok_buf[GSB_TOKEN_BUF_MAX];\n'
        '\tsize_t tok_len = 0;\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_issue(&sweet_sandbox_state, &req, tok_buf, sizeof(tok_buf), &tok_len);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\tif (rc != GSB_OK) {\n'
        '\t\treturn sweet_sandbox_errno(rc);\n'
        '\t}\n'
        '\treturn copyout(tok_buf, (user_addr_t)uargs.token_out, tok_len + 1u);\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_consume(struct proc *p, user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_consume_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tif (uargs.token == 0 || uargs.handle_out == 0 ||\n'
        '\t    uargs.token_len < 2 || uargs.token_len > GSB_TOKEN_BUF_MAX) {\n'
        '\t\treturn EINVAL;\n'
        '\t}\n'
        '\tchar tok_buf[GSB_TOKEN_BUF_MAX];\n'
        '\tsize_t copied = 0;\n'
        '\terr = copyinstr((user_addr_t)uargs.token, tok_buf, (size_t)uargs.token_len, &copied);\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tint32_t pid = proc_pid(p);\n'
        '\tuint32_t pidver = (uint32_t)proc_pidversion(p);\n'
        '\tint64_t handle = -1;\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_consume(&sweet_sandbox_state, pid, pidver, tok_buf, &handle);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\tif (rc != GSB_OK) {\n'
        '\t\treturn sweet_sandbox_errno(rc);\n'
        '\t}\n'
        '\terr = copyout(&handle, (user_addr_t)uargs.handle_out, sizeof(handle));\n'
        '\tif (err != 0) {\n'
        '\t\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\t\t(void)gsb_release_handle(&sweet_sandbox_state, pid, pidver, handle);\n'
        '\t\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\treturn 0;\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_release(struct proc *p, user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_release_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tint32_t pid = proc_pid(p);\n'
        '\tuint32_t pidver = (uint32_t)proc_pidversion(p);\n'
        '\tif (uargs.release_path != 0 || uargs.legacy_path != 0) {\n'
        '\t\tuser_addr_t upath = uargs.release_path != 0\n'
        '\t\t    ? (user_addr_t)uargs.release_path\n'
        '\t\t    : (user_addr_t)uargs.legacy_path;\n'
        '\t\tchar path_buf[GSB_PATH_MAX];\n'
        '\t\tsize_t copied = 0;\n'
        '\t\terr = copyinstr(upath, path_buf, sizeof(path_buf), &copied);\n'
        '\t\tif (err != 0) {\n'
        '\t\t\treturn err;\n'
        '\t\t}\n'
        '\t\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\t\tint rc = gsb_release_file(&sweet_sandbox_state, pid, pidver, path_buf);\n'
        '\t\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\t\treturn sweet_sandbox_errno(rc);\n'
        '\t}\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_release_handle(&sweet_sandbox_state, pid, pidver, uargs.handle);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\treturn sweet_sandbox_errno(rc);\n'
        '}\n'
        '\n'
        'static __attribute__((noinline)) int\n'
        'sweet_sandbox_op_update(struct proc *p, user_addr_t arg)\n'
        '{\n'
        '\tstruct gsb_update_args uargs;\n'
        '\tint err = copyin(arg, &uargs, sizeof(uargs));\n'
        '\tif (err != 0) {\n'
        '\t\treturn err;\n'
        '\t}\n'
        '\tint32_t pid = proc_pid(p);\n'
        '\tuint32_t pidver = (uint32_t)proc_pidversion(p);\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tint rc = gsb_update_handle(&sweet_sandbox_state, pid, pidver, uargs.handle);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\treturn sweet_sandbox_errno(rc);\n'
        '}\n'
        '\n'
        'static void\n'
        'sweet_sandbox_proc_notify_exit(struct proc *p)\n'
        '{\n'
        '\tif (p == NULL) {\n'
        '\t\treturn;\n'
        '\t}\n'
        '\tint32_t pid = proc_pid(p);\n'
        '\tuint32_t pidver = (uint32_t)proc_pidversion(p);\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\t(void)gsb_revoke_pid(&sweet_sandbox_state, pid, pidver);\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '}\n'
        '\n'
        'static int\n'
        'sweet_sandbox_syscall(struct proc *p, int call, user_addr_t arg)\n'
        '{\n'
        '\tif (call >= 0 && call < 64 && !(sweet_sandbox_seen & (1ULL << call))) {\n'
        '\t\tsweet_sandbox_seen |= 1ULL << call;\n'
        '\t\tchar name[32];\n'
        '\t\tproc_name(proc_pid(p), name, sizeof(name));\n'
        '\t\tprintf("SWEET Sandbox: %s op %d\\n", name, call);\n'
        '\t}\n'
        '\tswitch (call) {\n'
        '\tcase GSB_OP_CONTAINER_GET:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_container_get(arg) : EINVAL;\n'
        '\tcase GSB_OP_EXTENSION_ISSUE:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_issue(arg) : EINVAL;\n'
        '\tcase GSB_OP_EXTENSION_CONSUME:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_consume(p, arg) : EINVAL;\n'
        '\tcase GSB_OP_EXTENSION_RELEASE:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_release(p, arg) : EINVAL;\n'
        '\tcase GSB_OP_EXTENSION_UPDATE:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_update(p, arg) : EINVAL;\n'
        '\tcase GSB_OP_CONTAINER_SET:\n'
        '\t\treturn arg != 0 ? sweet_sandbox_op_container_set(arg) : EINVAL;\n'
        '\tcase GSB_OP_CONTAINER_EXPECTED:\n'
        '\t\treturn ENOENT;\n'
        '\tdefault:\n'
        '\t\treturn 0;\n'
        '\t}\n'
        '}\n'
    )

    new = rep_sb(new, old_syscall, new_syscall)
    new = rep_sb(
        new,
        'static const struct mac_policy_ops sweet_sandbox_mac_ops = {\n'
        '\t.mpo_policy_syscall = sweet_sandbox_syscall,\n'
        '\t.mpo_priv_grant = sweet_sandbox_priv_grant,\n'
        '};\n',
        'static const struct mac_policy_ops sweet_sandbox_mac_ops = {\n'
        '\t.mpo_policy_syscall = sweet_sandbox_syscall,\n'
        '\t.mpo_priv_grant = sweet_sandbox_priv_grant,\n'
        '\t.mpo_proc_notify_exit = sweet_sandbox_proc_notify_exit,\n'
        '};\n',
    )
    new = rep_sb(
        new,
        '\terror = mac_policy_register(&sweet_sandbox_mac_conf, &sweet_sandbox_mac_handle, NULL);\n'
        '\tprintf("SWEET Sandbox: permissive policy %s (%d)\\n",\n'
        '\t    error ? "NOT registered" : "registered", error);\n',
        '\tuint8_t sb_seed[GSB_SECRET_BYTES];\n'
        '\tread_random(sb_seed, sizeof(sb_seed));\n'
        '\tlck_mtx_lock(&sweet_sandbox_lock);\n'
        '\tgsb_init(&sweet_sandbox_state, sb_seed, sizeof(sb_seed));\n'
        '\tlck_mtx_unlock(&sweet_sandbox_lock);\n'
        '\tgsb_memzero(sb_seed, sizeof(sb_seed));\n'
        '\terror = mac_policy_register(&sweet_sandbox_mac_conf, &sweet_sandbox_mac_handle, NULL);\n'
        '\tprintf("SWEET Sandbox: permissive policy + extension engine (max=%u) %s (%d)\\n",\n'
        '\t    GSB_MAX_EXTENSIONS, error ? "NOT registered" : "registered", error);\n',
    )

    hdr = kernel_source((repo / 'ios16/platform/giulia_sandbox_ext.h').read_text())
    patch_text = ''.join(difflib.unified_diff([], hdr.splitlines(True),
                                              fromfile='/dev/null',
                                              tofile='b/bsd/kern/giulia_sandbox_ext.h'))
    patch_text += ''.join(difflib.unified_diff(old.splitlines(True), new.splitlines(True),
                                               fromfile='a/' + target, tofile='b/' + target))
    (profile / '0094-giulia-sandbox-ext.patch').write_text(patch_text, encoding='utf-8', newline='\n')

def main():
    p = argparse.ArgumentParser()
    p.add_argument('--reference', type=Path, required=True)
    p.add_argument('--work', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--gui', action='store_true', help='Include bounded display/surface/HID compatibility services')
    p.add_argument('--touch', action='store_true', help='Include opt-in Ace 5 TouchCom v1 hardware bring-up')
    p.add_argument('--wifi', action='store_true', help='Include WCN7850 PCIe/MHI/QMI/WMI scan, single-station open/WPA2-CCMP transport and iOS16 IO80211 service')
    p.add_argument('--gpu', action='store_true', help='Include opt-in A750 firmware/host-memory preparation and gated power observation; not acceleration')
    p.add_argument('--audio', action='store_true', help='Include ADSP/GLINK/SIPA coordinator; native platform/PCM provider still required')
    p.add_argument('--modem', action='store_true', help='Include unified modem lifecycle and shared resource broker (GUI profile)')
    p.add_argument('--debug-userland', type=Path, help='Exact signed debug daemon/shell manifest from offline staging')
    p.add_argument('--dualboot-ios-root', help='Optional dual-boot LUN 0 identity ("guid", explicit Disk GUID UUID, or post-repartition sda LBA 0..1 CRC32 0x...) to bind XNU UFS strictly to sda16 ios_root via slot-agnostic Disk GUID + GPT Header CRC32 verification')
    a = p.parse_args()
    if a.touch and not a.gui:p.error('--touch requires --gui')
    if a.wifi and not a.gui:p.error('--wifi requires --gui')
    if a.gpu and not a.gui:p.error('--gpu requires --gui')
    if a.audio and not a.gui:p.error('--audio requires --gui')
    if a.modem and not a.gui:p.error('--modem requires --gui')
    if a.debug_userland and not a.gui:p.error('--debug-userland requires --gui')
    debug_trust=debug_trust_source(a.debug_userland) if a.debug_userland else None
    revision = subprocess.check_output(['git', '-C', str(a.reference), 'rev-parse', 'HEAD'], text=True).strip()
    if revision != 'd68e05df683f863f054b0f9c063c54d2b1342b2a':
        raise RuntimeError('Unpinned reference checkout')
    shutil.copytree(a.reference / 'xnu', a.work)
    v = a.work / 'vermeer'
    usb, probe, block = [v / f'vermeer_{n}.c' for n in ['usb_debug','ufs_probe','ufs_block']]
    # Allocator-owned physically contiguous pages, bounded by the boot memory
    # actually passed to XNU. Never infer an owned range from the K70 addresses.
    for name in ['vermeer_ufs_dma.h','vermeer_usb_protocol.h']:
        path = v / name
        edit(path, '#include <sys/types.h>', '#include <sys/types.h>\nextern unsigned long gPhysBase, gPhysSize;')
    edit(v/'vermeer_ufs_dma.h', 'if (pa >= 0xc0000000ULL && pa <= 0xd0000000ULL - VU_DMA_SIZE) return 1;',
         'if (pa < gPhysBase || gPhysSize < VU_DMA_SIZE || pa - gPhysBase > gPhysSize - VU_DMA_SIZE) return 0;\n    if (pa <= 0x100000000ULL - VU_DMA_SIZE) return 1;')
    edit(v/'vermeer_ufs_dma.h', 'pa >= 0x8c0000000ULL && pa <= 0x940000000ULL - VU_DMA_SIZE',
         'pa <= (1ULL << 36) - VU_DMA_SIZE')
    edit(v/'vermeer_usb_protocol.h', 'size!=0x4000 ||', '(size!=0x4000 && size!=0x8000) ||')
    edit(v/'vermeer_usb_protocol.h', 'pa<0x8c0000000ULL ||\n        pa>=0x940000000ULL || size>0x940000000ULL-pa',
         'pa<gPhysBase ||\n        gPhysSize<size || pa-gPhysBase>gPhysSize-size')
    for path in [usb, probe]:
        edit(path, '0x4c017e69', '0x4c017e6b')
        edit(path, '0x60000046', '0x60000047')
    edit(usb, 'i<105', 'i<107')
    edit(usb, 'cb>=70', 'cb>=71')
    edit(usb, '0xd0000', '0x100000')
    edit(usb, 'K70DBG004', 'ACE5DBG001', 4)
    edit(usb, 'Vermeer Lab', 'Giulia Lab')
    edit(usb, 'Vermeer XNU Debug', 'Ace 5 XNU Debug')
    # SCR0 is logged, not compared to an unobserved K70 value; stream and
    # context policy remains mandatory, including VA64 for high addresses.
    edit(usb, 'read_reg(s,0)!=0x00280406 || ', '')
    edit(usb, 'return vusb_route_identity(route,cbar,sctlr)!=0;',
         'return vusb_route_identity(route,cbar,sctlr)!=0 &&\n        (((route>>16)&3)==1 || (read_reg(s,0x1800+4*cb)&1));')
    edit(probe, '0x90000', '0x100000')
    edit(probe, '61842431U', '61321215U')
    edit(probe, '0x45fbee46U', '0x3ce69154U')
    # Embed a C-compatible guarded context handoff; the generated source patch
    # then carries the entire implementation with correct hunk lengths.
    guard = (Path(__file__).resolve().parents[1]/'ios16/storage/giulia_smmu.h').read_text()
    guard = guard.replace('#include <stdint.h>', '')
    edit(probe, 'static int identity_candidate(void)', guard + '\nstatic uint32_t gs_r(unsigned o) { return rd(SMMU+o); }\n'
         'static void gs_w(unsigned o,uint32_t v) { *(volatile uint32_t *)(SMMU+o)=v; __asm__ volatile("dsb sy" ::: "memory"); }\n'
         'static int giulia_take(void) { return gs_take(gs_r,gs_w,!rd(UFS+0x60)&&!rd(UFS+0x58)&&!rd(UFS+0x78)); }\n'
         'static int giulia_restore(void) { return gs_restore(gs_r,gs_w,!rd(UFS+0x60)&&!rd(UFS+0x58)&&!rd(UFS+0x78)); }\n'
         'static int identity_candidate(void)')
    text=probe.read_text(); start=text.index('    if (rd(SMMU + 0x20)',text.index('static int identity_candidate'))
    end=text.index('    /* Static buffer range',start)
    text=text[:start]+'    if (gs_plan(gs_r)) return 1;\n'+text[end:]; probe.write_text(text)
    edit(probe,'    wr(0x50, vu_lo(dma_pa));','    if (giulia_take()) return ENXIO;\n    wr(0x50, vu_lo(dma_pa));')
    edit(probe,'            wr(0x50, oldlo);','            if (giulia_restore()) return ENXIO;\n            wr(0x50, oldlo);')
    edit(probe,'0x80058','0xc6058')
    edit(block,'    wr(0x50, vu_lo(dma_pa));','    if (giulia_take()) return ENXIO;\n    wr(0x50, vu_lo(dma_pa));')
    edit(block,'    wr(0x50, vb.oldlo);','    if (giulia_restore()) { vb.failed=true; return; }\n    wr(0x50, vb.oldlo);')
    edit(v/'vermeer_media_policy.h','2570304ULL','3920350ULL')
    edit(v/'vermeer_media_policy.h','59272123ULL','57400861ULL')
    edit(block,'g.first != 2570304 || g.blocks != 59272123','g.first != 3920350 || g.blocks != 57400861')
    if a.dualboot_ios_root:
        from ios16_dualboot_ufs import apply_dualboot_ios_root_binding
        apply_dualboot_ios_root_binding(v, block, probe, a.dualboot_ios_root)
    # C6: Fast 128 KiB non-spinning UFS transport (ported from 0069-sweet-ufs-faster.patch).
    edit(v/'vermeer_ufs_dma.h', '#define VU_DMA_SIZE 0x8000U', '#define VU_DMA_SIZE 0x24000U')
    edit(v/'vermeer_media_policy.h', 'count && count <= 2 &&', 'count && count <= 32 &&')
    edit(probe, '#include <kern/clock.h>', '#include <kern/clock.h>\n#include <kern/sched_prim.h>')
    edit(probe, 'extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);',
         'extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);\n'
         'extern int get_preemption_level(void);')
    edit(probe, 'static int high_dma_enabled;',
         'static int high_dma_enabled;\nstatic bool ufs_sleep_ready;\nstatic int ufs_wait_chan;')
    edit(probe, '#define DMA_END (DATA + 8192)',
         '#define VU_DATA_MAX 131072U\n#define DMA_END (DATA + VU_DATA_MAX)')
    edit(probe,
         'static void dma_sync(void)\n{\n    flush_dcache64((addr64_t)dma_pa, DMA_SIZE, TRUE);\n}',
         'static void dma_sync_range(unsigned off, unsigned len)\n{\n'
         '    flush_dcache64((addr64_t)(dma_pa + off), len, TRUE);\n}\n'
         'static void dma_clean_range(unsigned off, unsigned len)\n{\n'
         '    clean_dcache64((addr64_t)(dma_pa + off), len, TRUE);\n}\n'
         'static void dma_sync(void)\n{\n    flush_dcache64((addr64_t)dma_pa, DMA_SIZE, TRUE);\n}')
    edit(probe,
         'static int wait_register(unsigned off, uint32_t mask, uint32_t expected, unsigned seconds)\n'
         '{\n'
         '    uint64_t end = ticks() + seconds * R("cntfrq_el0");\n'
         '    do {\n'
         '        if ((rd(UFS + off) & mask) == expected) return 0;\n'
         '        __asm__ volatile("yield");\n'
         '    } while (ticks() < end);\n'
         '    return 1;\n'
         '}\n'
         'static void zero(uintptr_t p, unsigned n)\n'
         '{\n'
         '    for (unsigned i = 0; i < n; i++) *(volatile uint8_t *)(p + i) = 0;\n'
         '}',
         'static int wait_register(unsigned off, uint32_t mask, uint32_t expected, unsigned seconds)\n'
         '{\n'
         '    uint64_t freq = R("cntfrq_el0");\n'
         '    uint64_t start = ticks();\n'
         '    uint64_t end = start + (uint64_t)seconds * freq;\n'
         '    bool sleepable = off == 0x58 && ufs_sleep_ready && ml_get_interrupts_enabled() &&\n'
         '        !ml_at_interrupt_context() && get_preemption_level() == 0;\n'
         '    uint64_t spin_end = start + (freq / 20000ULL);\n'
         '    uint64_t sleep_interval = 0;\n'
         '    if (sleepable) nanoseconds_to_absolutetime(200ULL * NSEC_PER_USEC, &sleep_interval);\n'
         '    for (;;) {\n'
         '        if ((rd(UFS + off) & mask) == expected) return 0;\n'
         '        uint64_t now = ticks();\n'
         '        if (now >= end) return 1;\n'
         '        if (sleepable && now >= spin_end) {\n'
         '            uint64_t abs_now = mach_absolute_time();\n'
         '            if (assert_wait_deadline_with_leeway((event_t)&ufs_wait_chan, THREAD_UNINT,\n'
         '                TIMEOUT_URGENCY_SYS_CRITICAL, abs_now + sleep_interval, 0) == THREAD_WAITING) {\n'
         '                thread_block(THREAD_CONTINUE_NULL);\n'
         '            }\n'
         '        } else {\n'
         '            __asm__ volatile("yield");\n'
         '        }\n'
         '    }\n'
         '}')
    edit(probe, 'write = opcode == 0x2a && length && length <= 8192',
         'write = opcode == 0x2a && length && length <= VU_DATA_MAX')
    edit(probe, 'length && length <= 8192 && !(length % 4096)',
         'length && length <= VU_DATA_MAX && !(length % 4096)')
    edit(probe,
         '    zero(DMA, 32);\n    zero(COMMAND, 1040);\n    if (!write) zero(DATA, 8192);',
         '    bzero((void *)DMA, 32);\n    bzero((void *)COMMAND, 32);\n'
         '    bzero((void *)(COMMAND + 512), 512);\n    if (length) bzero((void *)(COMMAND + 1024), 16);')
    edit(probe,
         '    dma_sync();\n'
         '    __asm__ volatile("dsb sy" ::: "memory");\n'
         '    wr(0x58, 1);\n'
         '    if (wait_register(0x58, 1, 0, opcode == 0x1b || write || sync ? 10 : 1)) return 1;\n'
         '    __asm__ volatile("dsb sy" ::: "memory");\n'
         '    dma_sync();',
         '    dma_clean_range(0, 32);\n'
         '    dma_clean_range(0x1000, 32);\n'
         '    dma_sync_range(0x1200, 512);\n'
         '    if (length) {\n'
         '        dma_clean_range(0x1400, 16);\n'
         '        if (write) dma_clean_range(0x4000, length);\n'
         '        else dma_sync_range(0x4000, length);\n'
         '    }\n'
         '    __asm__ volatile("dsb sy" ::: "memory");\n'
         '    wr(0x58, 1);\n'
         '    if (wait_register(0x58, 1, 0, opcode == 0x1b || write || sync ? 10 : 1)) return 1;\n'
         '    __asm__ volatile("dsb sy" ::: "memory");\n'
         '    dma_sync_range(0, 32);\n'
         '    dma_sync_range(0x1200, 512);\n'
         '    if (length && !write) dma_sync_range(0x4000, length);')
    edit(probe, '    zero(DMA, DMA_END - DMA);', '    bzero((void *)DMA, DMA_END - DMA);\n    dma_sync();')
    edit(block, '    zero(DMA, DMA_SIZE);', '    bzero((void *)DMA, DMA_SIZE);')
    edit(block, '    if (!vb.owned) return;', '    ufs_sleep_ready = false;\n    if (!vb.owned) return;')
    edit(block, 'if (!count || count > 2 || lba > EXPECTED_LAST_LBA',
         'if (!count || count > 32 || lba > EXPECTED_LAST_LBA')
    edit(block, '8192 - skip', 'VU_DATA_MAX - skip', 3)
    edit(block, '8192 / vb.secsize', 'VU_DATA_MAX / vb.secsize', 2)
    edit(block, '    vb.ready = true;', '    vb.ready = true;\n    ufs_sleep_ready = true;')
    # Start the scheduler-based CDC worker at root selection, BEFORE UFS I/O.
    hook=v/'0021-vermeer-ios-root-hook.patch'
    edit(hook,'+766,22','+766,33')
    edit(hook,'+\t\tint error = vermeer_ufs_ios_rootdev(root);',
         '+\t\textern void vermeer_usb_debug_start(void);\n+\t\tvermeer_usb_debug_start();\n'
         '+\t\tint giulia_probe = 0;\n+\t\tPE_parse_boot_argn("giulia_ufs_probe", &giulia_probe, sizeof(giulia_probe));\n'
         '+\t\tif (giulia_probe == 1) {\n+\t\t\textern int vermeer_ufs_probe(void);\n'
         '+\t\t\tint probe_error = vermeer_ufs_probe();\n'
         '+\t\t\tIOLog("GIULIA: UFS read probe result %d; USB console remains active\\n", probe_error);\n'
         '+\t\t\t/* Keep the scheduler alive for CDC enumeration after a failed read. */\n'
         '+\t\t\tfor (;;) IOSleep(1000);\n+\t\t}\n'
         '+\t\tint error = vermeer_ufs_ios_rootdev(root);')
    if a.gui:
        edit(usb,'static void command_line(void)','extern int sweet_sample_request(void);\nstatic void command_line(void)')
        edit(usb,'    else if (!strcmp(u.command,"status"))',
             '    else if (!strcmp(u.command,"sample")) printf("GIULIA DEBUG: sample wake requested=%d\\n",sweet_sample_request());\n'
             '    else if (!strcmp(u.command,"status"))')
        edit(usb,'help/status/ping/replay','help/status/ping/replay/sample')
        edit(usb,'commands help status ping replay;','commands help status ping replay sample;')
    terminal_sources(usb, block, edit, wifi=a.wifi, gui=a.gui, gpu=a.gpu, audio=a.audio, modem=a.modem)
    has_platform = bool(a.wifi or a.gpu or a.audio or a.modem)
    if has_platform:
        edit(usb,
             '#ifndef GIULIA_PLATFORM_INCLUDED\n#define GIULIA_PLATFORM_INCLUDED 0\n#endif',
             '#define GIULIA_PLATFORM_INCLUDED 1')
    edit(usb, 'power.status battery.status idle.status',
         'power.status battery.status idle.status platform.pas.probe platform.smem.status')
    # Wave 2: High-Speed USB 2.0 CDC ACM 32 KiB DMA (16 KiB Bulk IN TX, 4 KiB Bulk OUT RX)
    # and zero-backoff active burst pacing (0 us burst -> 200 us active -> 1 ms warm -> 8 ms idle).
    edit(usb,
         '#define RX 0x1800\n#define TX 0x2000\n#define RX_SIZE 512\n#define TX_SIZE 2048\n#define DMA_SIZE 0x4000',
         '#define RX 0x2000\n#define TX 0x4000\n#define RX_SIZE 4096\n#define TX_SIZE 16384\n#define DMA_SIZE 0x8000')
    edit(usb, '    gs_register();\n    while (!u.failed) {\n        unsigned count=rd(GEVNTCOUNT)&0xffff;',
         '    gs_register();\n    struct gtusb_pacing pace={0,0,0};\n    while (!u.failed) {\n'
         '        uint64_t tx_before=u.tx_bytes;\n        unsigned count=rd(GEVNTCOUNT)&0xffff;')
    edit(usb, '        uint64_t deadline;clock_interval_to_deadline(1,NSEC_PER_MSEC,&deadline);',
         '        unsigned wait_us=gtusb_pace_step(&pace,count!=0,u.tx_bytes!=tx_before,u.busy[3]);\n'
         '        if (!wait_us) continue;\n'
         '        uint64_t deadline;clock_interval_to_deadline(wait_us,NSEC_PER_USEC,&deadline);')
    # Keep KernelConfigTables.cpp CPU IONameMatch from 0020, drop stale Vermeer SweetCPU.cpp logs
    # so upstream 0065-sweet-smp-psci.patch and 0078-sweet-smp-8-cores.patch apply unmodified.
    cpu_match = v / '0020-vermeer-boot-cpu-match.patch'
    cpu_match_text = cpu_match.read_text(errors='surrogateescape')
    marker = 'diff --git a/iokit/Kernel/arm/SweetCPU.cpp'
    if cpu_match_text.count(marker) != 1:
        raise RuntimeError('Source drift: 0020-vermeer-boot-cpu-match.patch')
    cpu_match.write_text(cpu_match_text.split(marker, 1)[0], errors='surrogateescape')
    sys.argv = [str(a.reference/'tools/prepare_vermeer.py'),str(a.work/'patches'),str(a.out),'--ios-gui' if a.gui else '--ios']
    runpy.run_path(sys.argv[0], run_name='__main__')
    for smp_name in ('0065-sweet-smp-psci.patch', '0078-sweet-smp-8-cores.patch'):
        shutil.copyfile(a.reference / 'xnu/patches' / smp_name, a.out / smp_name)
    for path in a.out.glob('*.patch'):
        text=path.read_text(errors='surrogateescape')
        for old,new in [('0xb8000000','0xd5100000'),('1440u','1264u'),('3200u','2780u'),
                        ('5760','5056'),('3168','2748'),('arm,cortex-a510','qcom,kryo'),('VERMEER USB:','GIULIA USB:'),
                        ('xiaomi,sweet','oneplus,giulia'),
                        ('strlcpy(name, "sweet",','strlcpy(name, "giulia",'),
                        ('strlcpy(name, "Redmi Note 10 Pro",','strlcpy(name, "OnePlus Ace 5",')]:
            text=text.replace(old,new)
        if a.gui:
            # Rewrite added, removed and context lines alike so the complete
            # display patch series still applies atomically. These standalone
            # decimal constants describe the reference panel/HID coordinates.
            text=re.sub(r'\b1440\b','1264',text)
            text=re.sub(r'\b3200\b','2780',text)
            text=text.replace('1440x3200','1264x2780').replace('VERMEER FB:','GIULIA FB:')
            text=text.replace('x > 1439 ? 1439','x > 1263 ? 1263').replace('y > 3199 ? 3199','y > 2779 ? 2779')
            text=text.replace('K70 framebuffer','Ace 5 framebuffer').replace('K70 panel','Ace 5 panel')
        path.write_text(text,errors='surrogateescape')
    # Shared ARM cache-attribute path, used by both Wi-Fi and display buffers.
    # Ace 5 RAM lives above 4 GiB: widen ppnum_t before the physical-page shift.
    cache_patch='0081-giulia-pmap-high-physical-cache-sync.patch'
    shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16'/cache_patch,a.out/cache_patch)
    reboot_patch='0082-giulia-fastboot-reboot.patch'
    shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16'/reboot_patch,a.out/reboot_patch)
    capture=(a.reference/'tools/capture-debug.ps1').read_text().replace('K70DBG004','ACE5DBG001')
    if a.gui:
        # Complete GUI logging consumes the service-image sampler even when
        # the optional physical touch driver is omitted.
        shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16/0070-giulia-service-images.patch',
                        a.out/'0070-giulia-service-images.patch')
        shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16/0071-giulia-on-demand-samples.patch',
                        a.out/'0071-giulia-on-demand-samples.patch')
        patch = ('--- a/iokit/conf/files.arm64\n+++ b/iokit/conf/files.arm64\n'
                 '@@ -13,3 +13,4 @@\n'
                 ' iokit/Kernel/arm/SweetEntitlements.cpp                           optional iokitcpp\n'
                 ' iokit/Kernel/arm/SweetKeyStore.cpp                               optional iokitcpp\n'
                 '+iokit/Kernel/arm/GiuliaAMFI.cpp                                  optional iokitcpp\n'
                 ' iokit/Kernel/arm/SweetWatchdog.cpp                               optional iokitcpp\n'
                 '--- a/iokit/KernelConfigTables.cpp\n+++ b/iokit/KernelConfigTables.cpp\n'
                 '@@ -51,3 +51,8 @@\n'
                 '     "     \'IOMatchCategory\' = AppleKeyStore;"\n'
                 '     "   },"\n'
                 '+    "   {"\n'
                 '+    "     \'IOClass\'         = AppleMobileFileIntegrity;"\n'
                 '+    "     \'IOProviderClass\' = IOResources;"\n'
                 '+    "     \'IOMatchCategory\' = AppleMobileFileIntegrity;"\n'
                 '+    "   },"\n'
                 '     "   {"\n')
        for name in ('GiuliaAMFI.cpp', 'giulia_trust_catalog.h'):
            data = (source_path(Path(__file__).resolve().parents[1], name)).read_text()
            if name=='GiuliaAMFI.cpp' and debug_trust:
                anchor='class AppleMobileFileIntegrity : public IOService {'
                expression='return gtc_contains(&view, hash, length) != 0;'
                if data.count(anchor)!=1 or data.count(expression)!=1:
                    raise ValueError('AMFI debug trust integration source drift')
                data=data.replace(anchor,debug_trust+'\n'+anchor).replace(expression,
                    'return giulia_debug_trusted(hash, length) || gtc_contains(&view, hash, length) != 0;')
            data = data.replace('#include <stdint.h>\n', '').replace('#include <stddef.h>\n', '')
            patch += ''.join(difflib.unified_diff([], data.splitlines(True),
                              fromfile='/dev/null', tofile='b/iokit/Kernel/arm/'+name))
        (a.out/'0072-giulia-read-only-trust-catalog.patch').write_text(patch)
        for name in ('0073-giulia-complete-boot-log.patch','0074-giulia-ios-pid-hibernate.patch'):
            shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16'/name,a.out/name)
        native_display_patch(a.out, Path(__file__).resolve().parents[1])
        from ios16_display_power import display_power_patch
        display_power_patch(a.out, Path(__file__).resolve().parents[1])
        from ios16_modules import emit_input_modules
        emit_input_modules(a.out, Path(__file__).resolve().parents[1], touch=a.touch)
        from ios16_modules import emit_optional_modules
        selected = [name for name in ("wifi", "gpu", "audio", "modem") if getattr(a, name)]
        emit_optional_modules(a.out, Path(__file__).resolve().parents[1], selected)
        capture=capture.replace("[ValidateSet('help','status','ping','replay')]","[ValidateSet('help','status','ping','replay','sample')]")
    emit_aks_quiet_patch(a.out)
    emit_smp_poc_patch(a.out, Path(__file__).resolve().parents[1], has_gpu=a.gpu)
    emit_cpufreq_patch(a.out, Path(__file__).resolve().parents[1], has_gui=a.gui)
    emit_battery_patch(a.out, Path(__file__).resolve().parents[1])
    emit_sandbox_ext_patch(a.out, Path(__file__).resolve().parents[1])
    emit_xcode26_iorpc_patch(a.out)
    emit_xcode26_headerpad_patch(a.out)
    (a.out/'capture-debug.ps1').write_text(capture)
    for name in ('debug-terminal.cmd', 'debug_terminal.py', 'ios16_screen.py', 'ios16_screen_viewer.html', 'terminal-requirements.txt'):
        shutil.copyfile(Path(__file__).resolve().parents[1]/'scripts'/name, a.out/name)
    shutil.copytree(Path(__file__).resolve().parents[1]/'ios16/userland',a.out/'userland')
    shutil.copyfile(Path(__file__).resolve().parents[1]/'ios16/common/giulia_debug_abi.h',a.out/'giulia_debug_abi.h')
    if a.debug_userland:
        shutil.copyfile(a.debug_userland,a.out/'debug-userland.json')
    checker=(a.reference/'tools/check_ios_kernel.py').read_text().replace('K70DBG004','ACE5DBG001').replace('VERMEER USB:','GIULIA USB:')
    if a.gui:
        checker=checker.replace('VERMEER FB:','GIULIA FB:').replace('1440x3200','1264x2780')
        checker=checker.replace('logical canvas 1125x2436 centered in 1264x2780',
                                'native panel 1264x2780 full coverage; UIKit canvas 1125x2436')
    (a.out/'check-kernel.py').write_text(checker)
    # A Windows working copy can contain CRLF even when Git stores LF. Copied
    # profile patches/scripts must match the Linux/macOS source they apply to.
    # Preserve every other byte, including upstream non-UTF8 source comments.
    for generated in a.out.iterdir():
        if generated.suffix in ('.patch', '.sh'):
            raw=generated.read_bytes()
            if b'\r\n' in raw:generated.write_bytes(raw.replace(b'\r\n',b'\n'))
    (a.out/'profile.json').write_text(json.dumps({'device':'OnePlus Ace 5 PKG110',
        'usb_terminal_protocol':2,
        'usb_cdc_high_speed_tuning':True,
        'usb_tx_buffer_bytes':16384,
        'usb_rx_buffer_bytes':4096,
        'haptics_probe_included':True,
        'haptics_hardware':'PM8550B SPMI v7 SID 7 HAP525_HV (0xf000/0xf100/0xf200)',
        'bt_uart_foundation_included':True,
        'bt_hardware':'WCN7850 (bt_kiwi) QUPv3 GENI HS-UART 0x00898000 (SPI 461, GPIO 16/17/18/24..27)',
        'high_physical_cache_sync_fix':True,
        'debug_userland_trust_included':bool(debug_trust),
        'usb_terminal_host':'debug-terminal.cmd',
        'usb_terminal_hardware_tested':False,
        'screen_forwarding_included':a.gui,
        'screen_forwarding_protocol':'GSC1 RGB565_LE up to 1264x2780, bounded CRC chunks, configurable max_size/max_fps' if a.gui else None,
        'screen_remote_input_included':a.gui,
        'screen_remote_input_protocol':'normalized touch, USB HID keyboard/modifiers and consumer buttons, 3-second release lease' if a.gui else None,
        'profile':'gui' if a.gui else 'base','requires_local_gui_adt':a.gui,
        'physical_touch_driver_included':a.touch,'touch_protocol':'TouchCom v1 legacy/FIFO or GPIO SPI' if a.touch else None,
        'wifi_runtime_included':a.wifi,
        'gpu_runtime_included':a.gpu,
        'gpu_terminal_included':a.gpu,
        'audio_runtime_included':a.audio,
        'audio_platform_provider_included':False,
        'modem_runtime_included':a.modem,
        'modem_runtime_abi':1 if a.modem else None,
        'modem_platform_broker_included':a.modem,
        'platform_broker_included':bool(a.wifi or a.gpu or a.audio or a.modem),
        'platform_terminal_included':bool(a.wifi or a.gpu or a.audio or a.modem),
        'sandbox_extension_engine_included':a.gui,
        'modem_native_provider_included':False,
        'modem_scope':'unified lifecycle, subscription/bearer/media/storage state and platform arbitration; native provider capability is explicit' if a.modem else None,
        'audio_scope':'pinned ADSP pack, boot/IPC/SIPA coordinator; native power/ICC and PCM provider missing' if a.audio else None,
        'gpu_scope':'pinned firmware, GMU host-memory preparation, optional gated read-only power/SMMU observation; no GPU submission' if a.gpu else None,
        'wifi_scope':'PCIe, MHI, QRTR/QMI, CE/HTC/WMI passive scan, IO80211 single-station open/WPA2-CCMP and TCL/REO Ethernet; hardware networking unverified' if a.wifi else None,
        'read_only_trust_catalog_query':a.gui,
        'complete_boot_logging_available':a.gui,
        'native_panel':{'width':1264,'height':2780,'stride':5056,
                        'presentation':'full-panel','touch':'full-panel normalized',
                        'uikit_canvas':[1125,2436]} if a.gui else None,
        'hardware_tested':False},indent=2)+'\n')

if __name__=='__main__': main()
