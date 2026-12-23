#!/usr/bin/env python3
"""Static check that the HFI allocation path and the stage machine are wired in.

The three HFI units (`giulia_gpu_hfi_alloc.h`, `..._pool.h`, `..._pump.h`) and
the stage framework are host tested, but the join with `GiuliaGPU.cpp` cannot be
compiled off-device. This check keeps that join honest: the members exist, the
pool is initialised only after the firmware memory is prepared, the pump runs
inside the worker, the stage plan is reachable from `gpu.stack`, and the stop
path never claims to have released pool memory.

It is a source-structure check, not a compilation: a green result means the
call sites and guards are present, not that the kernel links.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SERVICE = ROOT / "ios16" / "gpu" / "GiuliaGPU.cpp"
IMPL = ROOT / "ios16" / "gpu" / "giulia_gpu_hfi_alloc_impl.h"


def fail(message):
    print("HFI WIRING: " + message)
    raise SystemExit(1)


def require(text, needle, where):
    if needle not in text:
        fail("missing %r in %s" % (needle, where))


def block(lines, signature, where):
    """Line range of a function body, from its signature line to its closing brace."""
    start = None
    for index, line in enumerate(lines):
        if signature in line:
            start = index
            break
    if start is None:
        fail("missing %r in %s" % (signature, where))
    depth = 0
    opened = False
    for index in range(start, len(lines)):
        depth += lines[index].count("{") - lines[index].count("}")
        opened = opened or "{" in lines[index]
        if opened and depth <= 0:
            return start, index
    fail("unbalanced body for %r in %s" % (signature, where))


def main():
    if not SERVICE.is_file() or not IMPL.is_file():
        fail("service or implementation file missing")
    service = SERVICE.read_text(encoding="utf-8")
    impl = IMPL.read_text(encoding="utf-8")
    lines = service.splitlines()

    for header in ("giulia_gpu_hfi_alloc_pool.h", "giulia_gpu_hfi_pump.h",
                   "giulia_gpu_hfi_alloc_impl.h"):
        require(service, '#include "%s"' % header, "GiuliaGPU.cpp")

    class_line = next((i for i, line in enumerate(lines) if "OSDefineMetaClassAndStructors" in line), None)
    impl_line = next((i for i, line in enumerate(lines) if 'giulia_gpu_hfi_alloc_impl.h' in line), None)
    if class_line is None or impl_line is None or impl_line <= class_line:
        fail("the implementation header must be included after the class definition")
    if not lines[-1].strip().startswith("#endif"):
        fail("the service file must still end with the board-config guard")

    for member in ("struct gga_pool hfiAllocPool;", "struct gga_ops hfiAllocOps;",
                   "struct ggpp_state hfiPump;", "bool hfiAllocReady;"):
        require(service, member, "the GiuliaGPU class")

    start_begin, start_end = block(lines, "bool GiuliaGPU::start(", "GiuliaGPU.cpp")
    start_body = "\n".join(lines[start_begin:start_end + 1])
    require(start_body, "prepareMemory(&pack)", "start()")
    require(start_body, "hfiAllocInit();", "start()")
    if start_body.index("hfiAllocInit();") < start_body.index("prepareMemory(&pack)"):
        fail("the pool adapter must be initialised after the firmware memory is prepared")

    worker_begin, worker_end = block(lines, "void GiuliaGPU::worker(", "GiuliaGPU.cpp")
    worker_body = "\n".join(lines[worker_begin:worker_end + 1])
    require(worker_body, "hfiPumpOnce(", "worker()")
    require(worker_body, "gunyahPeriodic();", "worker()")

    report_begin, report_end = block(lines, "void GiuliaGPU::reportStatus()", "GiuliaGPU.cpp")
    require("\n".join(lines[report_begin:report_end + 1]), "hfiAllocReport();", "reportStatus()")

    stop_begin, stop_end = block(lines, "void GiuliaGPU::stop(", "GiuliaGPU.cpp")
    stop_body = "\n".join(lines[stop_begin:stop_end + 1])
    require(stop_body, "hfiPump.quarantined", "stop()")
    if "gga_pool_release(" in stop_body or "hfiAllocPool.failures=0" in stop_body:
        fail("stop() must not claim to release or reset pool state")

    for definition in ("uint64_t GiuliaGPU::hfiPoolAddress(",
                       "int GiuliaGPU::hfiPoolMap(",
                       "int GiuliaGPU::hfiPoolUnmap(",
                       "int GiuliaGPU::hfiPoolPublish(",
                       "int GiuliaGPU::hfiPoolBarrier(",
                       "void GiuliaGPU::hfiAllocInit()",
                       "int GiuliaGPU::hfiPumpOnce(",
                       "void GiuliaGPU::hfiAllocReport()"):
        require(impl, definition, "the implementation header")

    pump_begin, pump_end = block(impl.splitlines(), "int GiuliaGPU::hfiPumpOnce(", "impl")
    pump_body = "\n".join(impl.splitlines()[pump_begin:pump_end + 1])
    for guard in ("hfiAllocReady", "hostPrepared", "manualMemoryPinned",
                  "devMappingsManaged", "platformPoisoned", "gmuFaulted"):
        require(pump_body, guard, "hfiPumpOnce()")
    require(impl, "io.reserved=NULL", "hfiAllocInit()")
    if re.search(r"gga_pool_release\s*\(", impl):
        fail("the service must never call the responder's release path directly")

    print("HFI WIRING: members, init order, worker pump, report and stop path verified "
          "(source structure only, no compilation)")


def stack_wiring():
    terminal = (ROOT / "ios16" / "gpu" / "giulia_gpu_terminal.h").read_text(encoding="utf-8")
    require(terminal, "GGT_STACK", "giulia_gpu_terminal.h")
    require(terminal, 'gg_terminal_equal(command,"gpu.stack")', "giulia_gpu_terminal.h")
    service = SERVICE.read_text(encoding="utf-8")
    lines = service.splitlines()
    for header in ("giulia_gpu_stack.h", "giulia_gpu_stack_impl.h"):
        require(service, '#include "%s"' % header, "GiuliaGPU.cpp")
    for member in ("struct ggsk stackState;", "struct ggsk_ops stackOps[GGSK_STAGES];",
                   "bool stackReady;"):
        require(service, member, "the GiuliaGPU class")
    start_begin, start_end = block(lines, "bool GiuliaGPU::start(", "GiuliaGPU.cpp")
    start_body = "\n".join(lines[start_begin:start_end + 1])
    require(start_body, "stackInit();", "start()")
    if start_body.index("stackInit();") < start_body.index("prepareMemory(&pack)"):
        fail("the stage machine must be registered after the firmware memory is prepared")
    worker_begin, worker_end = block(lines, "void GiuliaGPU::worker(", "GiuliaGPU.cpp")
    worker_body = "\n".join(lines[worker_begin:worker_end + 1])
    require(worker_body, "GGT_STACK", "worker()")
    require(worker_body, "stackPlan()", "worker()")
    report_begin, report_end = block(lines, "void GiuliaGPU::reportStatus()", "GiuliaGPU.cpp")
    require("\n".join(lines[report_begin:report_end + 1]), "stackReport();", "reportStatus()")
    stop_begin, stop_end = block(lines, "void GiuliaGPU::stop(", "GiuliaGPU.cpp")
    require("\n".join(lines[stop_begin:stop_end + 1]), "ggsk_retreat", "stop()")
    impl = (ROOT / "ios16" / "gpu" / "giulia_gpu_stack_impl.h").read_text(encoding="utf-8")
    for definition in ("int GiuliaGPU::stackProbeBoot(", "int GiuliaGPU::stackProbeFirmware(",
                       "int GiuliaGPU::stackProbeMemory(", "void GiuliaGPU::stackInit()",
                       "int GiuliaGPU::stackPlan()", "void GiuliaGPU::stackReport()"):
        require(impl, definition, "giulia_gpu_stack_impl.h")
    require(impl, "policy.allow_device_writes=0", "stackInit()")
    require(impl, "GGSK_METAL", "stackPlan()")
    print("STACK WIRING: members, init order, gpu.stack command, report and retreat verified "
          "(source structure only, no compilation)")


def share_wiring():
    terminal = (ROOT / "ios16" / "gpu" / "giulia_gpu_terminal.h").read_text(encoding="utf-8")
    require(terminal, "GGT_SHARE", "giulia_gpu_terminal.h")
    require(terminal, 'gg_terminal_equal(command,"gpu.share")', "giulia_gpu_terminal.h")
    service = SERVICE.read_text(encoding="utf-8")
    lines = service.splitlines()
    for header in ("giulia_gpu_share_runtime.h", "giulia_gpu_share_impl.h"):
        require(service, '#include "%s"' % header, "GiuliaGPU.cpp")
    for member in ("struct ggsr_state shareRuntime;", "struct ggsh_owner shareOwner;",
                   "struct ggsr_gate shareGate;", "bool shareControlAllocate();"):
        require(service, member, "the GiuliaGPU class")
    worker_begin, worker_end = block(lines, "void GiuliaGPU::worker(", "GiuliaGPU.cpp")
    worker_body = "\n".join(lines[worker_begin:worker_end + 1])
    require(worker_body, "GGT_SHARE", "worker()")
    require(worker_body, "shareCommand()", "worker()")
    report_begin, report_end = block(lines, "void GiuliaGPU::reportStatus()", "GiuliaGPU.cpp")
    require("\n".join(lines[report_begin:report_end + 1]), "shareReport();", "reportStatus()")
    release_begin, release_end = block(lines, "void GiuliaGPU::releaseResources()", "GiuliaGPU.cpp")
    release_body = "\n".join(lines[release_begin:release_end + 1])
    require(release_body, "shareRuntime.prepared", "releaseResources()")
    impl = (ROOT / "ios16" / "gpu" / "giulia_gpu_share_impl.h").read_text(encoding="utf-8")
    for definition in ("int GiuliaGPU::shareLive(", "int GiuliaGPU::shareIdentity(",
                       "int GiuliaGPU::shareAuthorize(", "int GiuliaGPU::sharePublish(",
                       "int GiuliaGPU::shareCommand()", "void GiuliaGPU::shareReport()"):
        require(impl, definition, "giulia_gpu_share_impl.h")
    require(impl, "authority=unavailable", "shareAuthorize()")
    require(impl, "ggsr_prepare(", "shareCommand()")
    if "return 1;" in impl.split("int GiuliaGPU::shareAuthorize(")[1].split("}")[0]:
        fail("shareAuthorize() must not authorise anything without a real backend")
    require(service, "GGF_CARVEOUT_PHYSICAL", "shareControlAllocate()")
    print("SHARE WIRING: gpu.share command, owner/channel glue, control page and refusal path "
          "verified (source structure only, no compilation)")



def g3_probe_wiring():
    terminal = (ROOT / "ios16" / "gpu" / "giulia_gpu_terminal.h").read_text(encoding="utf-8")
    for token in ("GGT_CMDDB", "GGT_GMU_PROBE", "GGT_A750_START", "GGT_A750_RING", "GGT_A750_IB1",
                  "GGT_A750_ONLINE", "GGT_A750_OFFLINE", "GGT_A750_BLIT", "GGT_A750_UABI_SMOKE", "GGT_A750_COMPUTE", "GGT_A750_DRAW3D", "GGT_A750_TEX", "GGT_A750_PRESENT", "GGT_A750_PRESENT_CLEAR", "GGT_A750_UC_SMOKE", "GGT_A750_UC_COMPUTE",
                  'gg_terminal_equal(command,"gpu.cmddb")',
                  'gg_terminal_equal(command,"gpu.gmu.probe")',
                  'gg_terminal_equal(command,"gpu.a750.start")',
                  'gg_terminal_equal(command,"gpu.a750.ring")',
                  'gg_terminal_equal(command,"gpu.a750.ib1")',
                  'gg_terminal_equal(command,"gpu.a750.online")',
                  'gg_terminal_equal(command,"gpu.a750.offline")',
                  'gg_terminal_equal(command,"gpu.a750.blit")',
                  'gg_terminal_equal(command,"gpu.a750.uabi_smoke")',
                  'gg_terminal_equal(command,"gpu.a750.compute")',
                  'gg_terminal_equal(command,"gpu.a750.draw3d")',
                  'gg_terminal_equal(command,"gpu.a750.tex")',
                  'gg_terminal_equal(command,"gpu.a750.present")',
                  'gg_terminal_equal(command,"gpu.a750.present.clear")',
                  'gg_terminal_equal(command,"gpu.a750.uc_smoke")',
                  'gg_terminal_equal(command,"gpu.a750.uc_compute")'):
        require(terminal, token, "giulia_gpu_terminal.h")
    service = SERVICE.read_text(encoding="utf-8")
    lines = service.splitlines()
    for header in ("giulia_gpu_cmd_db.h", "giulia_gpu_a750_legacy_hfi.h",
                   "giulia_gpu_g3_probe.h", "giulia_gpu_a750_start.h",
                   "giulia_gpu_a750_ring.h", "giulia_gpu_a750_live.h",
                   "giulia_gpu_a750_blit.h", "giulia_gpu_a750_compute.h", "giulia_gpu_a750_draw3d.h", "giulia_gpu_a750_tex.h", "giulia_gpu_uabi.h", "giulia_gpu_submit.h",
                   "giulia_gpu_userclient.h", "giulia_gpu_userclient_impl.h"):
        require(service, '#include "%s"' % header, "GiuliaGPU.cpp")
    require(service, "static_assert(sizeof(GiuliaGPU) <= 16384u", "GiuliaGPU.cpp")
    require(service, "newUserClient(", "GiuliaGPU.cpp")
    require(service, 'kIOUserClientClassKey,"GiuliaGPUUserClient"', "GiuliaGPU.cpp")
    start_begin, start_end = block(lines, "bool GiuliaGPU::start(", "GiuliaGPU.cpp")
    start_body = "\n".join(lines[start_begin:start_end + 1])
    if ("cmdDbCommand(" in start_body or "gmuProbeCommand(" in start_body or
            "a750StartCommand(" in start_body or "a750RingCommand(" in start_body or
            "a750Ib1Command(" in start_body or "a750OnlineCommand(" in start_body or
            "a750OfflineCommand(" in start_body or "a750BlitCommand(" in start_body or
            "a750UabiSmokeCommand(" in start_body or "a750ComputeCommand(" in start_body or
            "a750Draw3dCommand(" in start_body or "a750TexCommand(" in start_body or
            "a750PresentCommand(" in start_body or "a750PresentClearCommand(" in start_body or
            "a750UcSmokeCommand(" in start_body or "a750UcComputeCommand(" in start_body):
        fail("G3/G4/G5 commands must never run automatically in start()")
    worker_begin, worker_end = block(lines, "void GiuliaGPU::worker(", "GiuliaGPU.cpp")
    worker_body = "\n".join(lines[worker_begin:worker_end + 1])
    for token in ("GGT_CMDDB", "cmdDbCommand()", "GGT_GMU_PROBE", "gmuProbeCommand()",
                  "GGT_A750_START", "a750StartCommand()", "GGT_A750_RING", "a750RingCommand()",
                  "GGT_A750_IB1", "a750Ib1Command()",
                  "GGT_A750_ONLINE", "a750OnlineCommand()",
                  "GGT_A750_OFFLINE", "a750OfflineCommand()",
                  "GGT_A750_BLIT", "a750BlitCommand()",
                  "GGT_A750_UABI_SMOKE", "a750UabiSmokeCommand()",
                  "GGT_A750_COMPUTE", "a750ComputeCommand()",
                  "GGT_A750_DRAW3D", "a750Draw3dCommand()",
                  "GGT_A750_TEX", "a750TexCommand()",
                  "GGT_A750_PRESENT", "a750PresentCommand()",
                  "GGT_A750_PRESENT_CLEAR", "a750PresentClearCommand()",
                  "GGT_A750_UC_SMOKE", "a750UcSmokeCommand()",
                  "GGT_A750_UC_COMPUTE", "a750UcComputeCommand()"):
        require(worker_body, token, "worker()")
    gmu_impl = (ROOT / "ios16" / "gpu" / "giulia_gpu_gmu_impl.h").read_text(encoding="utf-8")
    for token in ("int GiuliaGPU::cmdDbCommand()", "int GiuliaGPU::gmuProbeCommand()",
                  "int GiuliaGPU::a750StartCommand()", "int GiuliaGPU::a750RingCommand()",
                  "int GiuliaGPU::a750Ib1Command()", "int GiuliaGPU::a750OnlineCommand()",
                  "int GiuliaGPU::a750OfflineCommand()", "int GiuliaGPU::a750BlitCommand()",
                  "int GiuliaGPU::a750UabiSmokeCommand()", "int GiuliaGPU::a750ComputeCommand()",
                  "int GiuliaGPU::a750Draw3dCommand()",
                  "int GiuliaGPU::a750TexCommand()",
                  "int GiuliaGPU::a750PresentCommand()",
                  "int GiuliaGPU::a750PresentClearCommand()",
                  "giulia_debug", "firmwarePowerState!=GGPH_PREPARED",
                  'ldr %w0, [%1]', 'str %w0, [%1]', 'ldr %0, [%1]', 'str %0, [%1]'):
        require(gmu_impl, token, "giulia_gpu_gmu_impl.h")
    uc_impl = (ROOT / "ios16" / "gpu" / "giulia_gpu_userclient_impl.h").read_text(encoding="utf-8")
    for token in ("class GiuliaGPUUserClient : public IOUserClient",
                  "GiuliaGPU::newUserClient(", "GiuliaGPUUserClient::externalMethod(",
                  "GiuliaGPUUserClient::clientMemoryForType(",
                  "int GiuliaGPU::a750UcSmokeCommand()",
                  "int GiuliaGPU::a750UcComputeCommand()",
                  "ggu_uc_dispatch(", "ggu_ctx_teardown("):
        require(uc_impl, token, "giulia_gpu_userclient_impl.h")
    print("G3/G4/G5 PROBE WIRING: gpu.cmddb, gpu.gmu.probe, gpu.a750.start, gpu.a750.ring, gpu.a750.ib1, gpu.a750.online, gpu.a750.offline, GiuliaGPUUserClient (+clientMemoryForType), ESR.ISV=1 32/64-bit inline asm, power+debug gates and sizeof<=16384 verified")


if __name__ == "__main__":
    main()
    stack_wiring()
    share_wiring()
    g3_probe_wiring()
