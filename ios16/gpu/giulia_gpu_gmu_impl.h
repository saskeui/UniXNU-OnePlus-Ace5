/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * GMU boot adapter: the only place where gg_gmu_load()/gg_gmu_start() reach
 * real hardware. Included from GiuliaGPU.cpp after the class definition.
 *
 * The adapter maps the GMU window read/write (Normal NC), translates vendor
 * word offsets, and implements the vendor register preparation and HFI table
 * handoff from giulia_gpu_gmu_boot.h. It never releases the CM3 reset, writes
 * TCM outside the state machine, starts HFI without a verified queue table or
 * publishes an accelerator.
 */
#ifndef GIULIA_GPU_GMU_IMPL_H
#define GIULIA_GPU_GMU_IMPL_H

/* GMU window from the captured DT: 0x03d68000 / 0x37000. Vendor word offsets
 * are relative to 0x03d00000, so the window covers 0x68000..0x9f000. */
enum { GGU_GMU_BASE=0x03d68000, GGU_GMU_BYTES=0x37000,
       GGU_GMU_FIRST=0x68000, GGU_GMU_LAST=0x9f000 };

bool GiuliaGPU::gmuEnsureWindow()
{
    if(gmuWindowMapped)return true;
    if(!gmuMemory)
        gmuMemory=IOMemoryDescriptor::withPhysicalAddress(GGU_GMU_BASE,GGU_GMU_BYTES,
            kIODirectionInOut);
    if(!gmuMemory)return false;
    if(!gmuMap)gmuMap=gmuMemory->map(kIOMapInhibitCache);
    if(!gmuMap)return false;
    gmuWindowMapped=true;
    return true;
}
int GiuliaGPU::gmuReadWord(void *cookie,uint32_t reg,uint32_t *value)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    uint64_t offset;
    uintptr_t address;
    if(!self || !value)return 1;
    offset=(uint64_t)reg*4u;
    if(offset<GGU_GMU_FIRST || offset+4u>GGU_GMU_LAST)return 1;
    if(!self->gmuEnsureWindow())return 1;
    address=(uintptr_t)self->gmuMap->getVirtualAddress()+(size_t)(offset-GGU_GMU_FIRST);
#if defined(__aarch64__)
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(address) : "memory");
    *value=v;
#else
    *value=*(volatile uint32_t *)address;
#endif
    return 0;
}
int GiuliaGPU::gmuWriteWord(void *cookie,uint32_t reg,uint32_t value)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    uint64_t offset;
    uintptr_t address;
    if(!self)return 1;
    offset=(uint64_t)reg*4u;
    if(offset<GGU_GMU_FIRST || offset+4u>GGU_GMU_LAST)return 1;
    if(!self->gmuEnsureWindow() || self->gmuFaulted)return 1;
    address=(uintptr_t)self->gmuMap->getVirtualAddress()+(size_t)(offset-GGU_GMU_FIRST);
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]" : : "r"(value), "r"(address) : "memory");
#else
    *(volatile uint32_t *)address=value;
#endif
    return 0;
}
int GiuliaGPU::gmuBarrierFn(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
    return 0;
}
int GiuliaGPU::gmuWaitFn(void *cookie,unsigned us)
{
    (void)cookie;
    if(!us || us>1000u)return 1;
    IODelay(us);
    return 0;
}
/* The state machine may only touch the GMU when the firmware preparation is
 * complete, this service owns the memory, the window is mapped and SID 5
 * translation is live. No reset or clock mutation happens here. */
int GiuliaGPU::gmuPreconditions(void *cookie)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    if(!self)return 0;
    if(self->mode<3 || self->firmwarePowerState!=GGPH_PREPARED)return 0;
    if(!self->hostPrepared || !self->firmwareVerified)return 0;
    if(!self->gmuEnsureWindow())return 0;
    if(!self->smmuActive || self->gmuFaulted)return 0;
    return 1;
}
/* The ownership proof is the plan rebuilt from the pinned pack: allocation i
 * always belongs to plan entry i, so the GMU IOVA of every non-TCM block must
 * land inside its own reservation and already contain the exact payload. */
int GiuliaGPU::gmuRamMatches(void *cookie,uint32_t address,const uint8_t *data,size_t bytes)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    struct gg_fw_block *blocks;
    struct gg_reservation *plan;
    struct gg_pack pack;
    size_t count=0,reservations=0;
    int matched=0;
    if(!self || !data || !bytes || !self->firmwareMap)return 0;
    blocks=(struct gg_fw_block *)IOMalloc(sizeof(*blocks)*GG_FW_MAX_BLOCKS);
    plan=(struct gg_reservation *)IOMalloc(sizeof(*plan)*GG_FW_MAX_BLOCKS);
    if(blocks && plan &&
       gg_pack_open((const void *)(uintptr_t)self->firmwareMap->getVirtualAddress(),GG_FIRMWARE_PACK_BYTES,&pack) &&
       gg_fw_plan(pack.asset[0].data,pack.asset[0].size,blocks,GG_FW_MAX_BLOCKS,&count)==GG_FW_OK &&
       gg_memory_plan(blocks,count,plan,GG_FW_MAX_BLOCKS,&reservations)==GG_FW_OK) {
        for(size_t i=0;i<reservations && i<GG_FW_MAX_BLOCKS;i++) {
            const struct gg_reservation *r=&plan[i];
            uint8_t *cpu;
            if(address<r->iova || bytes>r->bytes || address-r->iova>r->bytes-bytes)continue;
            if(!self->allocations[i])break;
            cpu=(uint8_t *)self->allocations[i]->getBytesNoCopy();
            if(!cpu)break;
            matched=memcmp(cpu+(address-r->iova),data,bytes)==0;
            break;
        }
    }
    if(blocks)IOFree(blocks,sizeof(*blocks)*GG_FW_MAX_BLOCKS);
    if(plan)IOFree(plan,sizeof(*plan)*GG_FW_MAX_BLOCKS);
    return matched;
}
struct ggb_config GiuliaGPU::gmuConfigValues()
{
    struct ggb_config c;
    c.hfi_iova=GGH_IOVA;c.vrb_iova=GGH_VRB_IOVA;
    c.log_iova=GGH_LOG_IOVA;c.log_bytes=GGH_LOG_BYTES;
    /* ADRENO_GMU_REV(ADRENO_REV(7,9,1,0)) for qcom,adreno-gpu-gen7-9-1,
     * written to GENERAL_10 before reset release as the vendor does. */
    c.chip_rev=0x07090100u;
    return c;
}
int GiuliaGPU::gmuConfigureFn(void *cookie)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    struct gg_gmu_ops ops;
    struct ggb_config config;
    if(!self)return GGM_ARGUMENT;
    ops=self->gmuOps();config=self->gmuConfigValues();
    return ggb_configure(&ops,&self->gmuState,&config);
}
int GiuliaGPU::gmuHfiFn(void *cookie)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    struct gg_gmu_ops ops;
    struct ggb_config config;
    if(!self)return GGM_ARGUMENT;
    ops=self->gmuOps();config=self->gmuConfigValues();
    return ggb_prepare_hfi(&ops,&self->gmuState,&config);
}
int GiuliaGPU::gmuHealthyFn(void *cookie)
{
    GiuliaGPU *self=(GiuliaGPU *)cookie;
    return self && self->gmuWindowMapped && !self->gmuFaulted ? 1 : 0;
}
struct gg_gmu_ops GiuliaGPU::gmuOps()
{
    struct gg_gmu_ops ops={this,gmuReadWord,gmuWriteWord,gmuBarrierFn,gmuWaitFn,
        gmuPreconditions,gmuRamMatches,gmuConfigureFn,gmuHfiFn,gmuHealthyFn,
        giulia_gpu_log_event};
    return ops;
}
void GiuliaGPU::gmuReport()
{
    IOLog("GIULIA GPU GMU: power_prepared=%u smmu_active=%u window=%u loaded=%u started=%u reset_released=%u fw_ready=%u hfi_ready=%u writes=%u phase=%s error=%d quarantine=%u load_calls=%u start_calls=%u\n",
        firmwarePowerState==GGPH_PREPARED,smmuActive,gmuWindowMapped,
        gmuState.loaded,gmuActive,gmuState.reset_released,gmuState.fw_ready,
        gmuState.hfi_ready,gmuState.writes,gg_phase_name(GGD_GMU,gmuState.phase),
        (int)gmuState.error,gmuState.quarantined,gmuLoadCalls,gmuStartCalls);
}
int GiuliaGPU::gmuCommand(unsigned action)
{
    struct gg_gmu_ops ops=gmuOps();
    if(action==0) { gmuReport(); return 0; }
    if(action==1) {
        struct gg_pack pack;struct gg_fw_block *scratch;int result;
        if(!firmwareMap || !firmwareVerified || !hostPrepared) {
            IOLog("GIULIA GPU GMU: command=load rejected reason=firmware-or-memory-not-prepared\n");
            return 1;
        }
        if(firmwarePowerState!=GGPH_PREPARED || mode<3) {
            IOLog("GIULIA GPU GMU: command=load rejected reason=power-not-prepared prepared=%u mode=%u\n",
                firmwarePowerState==GGPH_PREPARED,mode);
            return 1;
        }
        if(!smmuActive) {
            IOLog("GIULIA GPU GMU: command=load rejected reason=smmu-inactive (SID 5 translation is a prerequisite)\n");
            return 1;
        }
        if(!gg_pack_open((const void *)(uintptr_t)firmwareMap->getVirtualAddress(),GG_FIRMWARE_PACK_BYTES,&pack)) {
            IOLog("GIULIA GPU GMU: command=load rejected reason=pack-open\n");
            return 1;
        }
        scratch=(struct gg_fw_block *)IOMalloc(sizeof(*scratch)*64);
        if(!scratch) {
            IOLog("GIULIA GPU GMU: command=load rejected reason=scratch-allocation\n");
            return 1;
        }
        result=giulia_gpu_gmu_load(&ops,&gmuState,pack.asset[0].data,
            (size_t)pack.asset[0].size,scratch,64);
        IOFree(scratch,sizeof(*scratch)*64);
        if(result)gmuFaulted=true;
        gmuLoadCalls++;
        gmuReport();
        IOLog("GIULIA GPU GMU: command=load result=%d\n",result);
        return result?1:0;
    }
    if(action==2) {
        int result;
        if(!gmuState.loaded || gmuState.quarantined) {
            IOLog("GIULIA GPU GMU: command=start rejected reason=not-loaded-or-quarantined loaded=%u quarantine=%u\n",
                gmuState.loaded,gmuState.quarantined);
            return 1;
        }
        result=giulia_gpu_gmu_start(&ops,&gmuState);
        gmuStartCalls++;
        if(result)gmuFaulted=true;
        else gmuActive=true;
        gmuReport();
        IOLog("GIULIA GPU GMU: command=start result=%d gmu_started=%u acceleration=0\n",
            result,gmuActive);
        return result?1:0;
    }
    return 1;
}

struct gg_g3_probe_ctx {
    GiuliaGPU *self;
    IOMemoryDescriptor *gmuRoMemory;
    IOMemoryMap *gmuRoMap;
};

static inline void gmuProbeBarrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
}

static __attribute__((noinline)) uint32_t gmuProbeMmioRead32(uintptr_t address)
{
    uint32_t value;
#if defined(__aarch64__)
    __asm__ volatile("ldr %w0, [%1]" : "=r"(value) : "r"(address) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    value=*(volatile uint32_t *)address;
    __sync_synchronize();
#endif
    return value;
}

int GiuliaGPU::gmuProbeRead(void *cookie,unsigned window,uint32_t offset,uint32_t *value)
{
    struct gg_g3_probe_ctx *ctx=(struct gg_g3_probe_ctx *)cookie;
    if(!ctx || !ctx->self || !value)return 1;
    if(window<(unsigned)GG_G3_WIN_GMU)
        return GiuliaGPU::readRegister(ctx->self,window,offset,value);
    if(window!=(unsigned)GG_G3_WIN_GMU || (offset&3u) ||
       offset>(uint32_t)GG_G3_GMU_WIN_BYTES-4u)return 1;
    if(!ctx->gmuRoMap) {
        if(!ctx->gmuRoMemory)
            ctx->gmuRoMemory=IOMemoryDescriptor::withPhysicalAddress(
                (uint64_t)GG_G3_GMU_WIN_BASE,(uint64_t)GG_G3_GMU_WIN_BYTES,kIODirectionIn);
        if(!ctx->gmuRoMemory)return 2;
        ctx->gmuRoMap=ctx->gmuRoMemory->map(kIOMapReadOnly|kIOMapInhibitCache);
        if(!ctx->gmuRoMap)return 3;
    }
    uintptr_t base=(uintptr_t)ctx->gmuRoMap->getVirtualAddress();
    if(!base)return 4;
    *value=gmuProbeMmioRead32(base+(size_t)offset);
    return 0;
}

int GiuliaGPU::gmuProbeDelay(void *cookie,unsigned us)
{
    (void)cookie;
    if(!us || us>(unsigned)GG_G3_AON_DELAY_US)return 1;
    IODelay(us);
    return 0;
}

/* Explicit read-only COM7 command `gpu.cmddb`: maps Qualcomm cmd-db
 * (0x81c60000 / 0x20000) read-only, parses live SM8650 ARC/BCM addresses,
 * and cross-validates legacy 3-queue HFI PERF_TABLE & BW_TABLE builders.
 * Zero device writes; gated on firmware_power_prepared == 1. */
int GiuliaGPU::cmdDbCommand()
{
    if(!hostPrepared || mode<3 || firmwarePowerState!=GGPH_PREPARED) {
        IOLog("GIULIA GPU CMDDB: rejected reason=power-not-prepared mode=%u prepared=%u host_prepared=%u\n",
            mode,(unsigned)(firmwarePowerState==GGPH_PREPARED),(unsigned)hostPrepared);
        return 1;
    }
    IOMemoryDescriptor *mem=IOMemoryDescriptor::withPhysicalAddress(
        (uint64_t)GG_CMD_DB_PHYS_ADDR,(uint64_t)GG_CMD_DB_MAX_BYTES,kIODirectionIn);
    IOMemoryMap *map=mem?mem->map(kIOMapReadOnly|kIOMapWriteCombineCache):NULL;
    if(!mem || !map) {
        IOLog("GIULIA GPU CMDDB: result=fail reason=map-failed phys=%#x bytes=%#x device_writes=0 acceleration=0\n",
            (unsigned)GG_CMD_DB_PHYS_ADDR,(unsigned)GG_CMD_DB_MAX_BYTES);
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(mem);
        return 1;
    }
    const void *buf=(const void *)(uintptr_t)map->getVirtualAddress();
    if(!buf) {
        IOLog("GIULIA GPU CMDDB: result=fail reason=null-va phys=%#x bytes=%#x device_writes=0 acceleration=0\n",
            (unsigned)GG_CMD_DB_PHYS_ADDR,(unsigned)GG_CMD_DB_MAX_BYTES);
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(mem);
        return 1;
    }
    struct gg_g3_cmddb_audit *audit=(struct gg_g3_cmddb_audit *)IOMalloc(sizeof(*audit));
    struct ggl_hfi_msg_perf_table *perf=(struct ggl_hfi_msg_perf_table *)IOMalloc(sizeof(*perf));
    struct ggl_hfi_msg_bw_table *bw=(struct ggl_hfi_msg_bw_table *)IOMalloc(sizeof(*bw));
    if(!audit || !perf || !bw) {
        IOLog("GIULIA GPU CMDDB: result=fail reason=oom device_writes=0 acceleration=0\n");
        if(bw)IOFree(bw,sizeof(*bw));
        if(perf)IOFree(perf,sizeof(*perf));
        if(audit)IOFree(audit,sizeof(*audit));
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(mem);
        return 1;
    }
    gmuProbeBarrier();
    int rc=gg_g3_audit_cmd_db(buf,(size_t)GG_CMD_DB_MAX_BYTES,audit,perf,bw);
    IOLog("GIULIA GPU CMDDB: phys=%#x bytes=%#x rc=%d version=%u magic=%#x device_writes=0\n",
        (unsigned)GG_CMD_DB_PHYS_ADDR,(unsigned)GG_CMD_DB_MAX_BYTES,
        audit->validate_rc,(unsigned)audit->version,(unsigned)audit->magic);
    if(audit->validate_rc==GG_CMD_DB_OK) {
        const char *const arcNames[4]={"gfx.lvl","mx.lvl","cx.lvl","gmxc.lvl"};
        const int arcRcs[4]={audit->gfx_rc,audit->mx_rc,audit->cx_rc,audit->gmxc_rc};
        const struct gg_cmd_db_arc *const arcs[4]={&audit->gfx,&audit->mx,&audit->cx,&audit->gmxc};
        for(unsigned i=0;i<4;++i) {
            unsigned cnt=(unsigned)arcs[i]->count;
            unsigned lo=cnt>1u?(unsigned)arcs[i]->levels[1]:(cnt?(unsigned)arcs[i]->levels[0]:0u);
            unsigned hi=cnt?(unsigned)arcs[i]->levels[cnt-1u]:0u;
            IOLog("GIULIA GPU CMDDB: arc=%s rc=%d addr=%#x count=%u min=%#x max=%#x\n",
                arcNames[i],arcRcs[i],(unsigned)arcs[i]->addr,cnt,lo,hi);
        }
        const char *const bcmNames[4]={"SH0","MC0","ACV","CN0"};
        const int bcmRcs[4]={audit->sh0_rc,audit->mc0_rc,audit->acv_rc,audit->cn0_rc};
        const struct gg_cmd_db_bcm *const bcms[4]={&audit->sh0,&audit->mc0,&audit->acv,&audit->cn0};
        for(unsigned i=0;i<4;++i) {
            IOLog("GIULIA GPU CMDDB: bcm=%s rc=%d addr=%#x unit=%u width=%u vcd=%u\n",
                bcmNames[i],bcmRcs[i],(unsigned)bcms[i]->addr,
                (unsigned)bcms[i]->unit,(unsigned)bcms[i]->width,(unsigned)bcms[i]->vcd);
        }
        IOLog("GIULIA GPU CMDDB: perf_table rc=%d hdr_rc=%d gpu_lvls=%u gmu_lvls=%u gmxc=%u gx_min=%#x gx_max=%#x cx_260=%#x cx_625=%#x\n",
            audit->perf_rc,audit->perf_hdr_rc,(unsigned)audit->num_gpu_levels,
            (unsigned)audit->num_gmu_levels,(unsigned)audit->gx_uses_gmxc,
            (unsigned)audit->gx_vote_min,(unsigned)audit->gx_vote_max,
            (unsigned)audit->cx_vote_260,(unsigned)audit->cx_vote_625);
        IOLog("GIULIA GPU CMDDB: bw_table rc=%d hdr_rc=%d lvls=%u ddr_n=%u ddr_mask=%#x cnoc_n=%u cnoc_mask=%#x sh0_max=%#x mc0_max=%#x acv_max=%#x\n",
            audit->bw_rc,audit->bw_hdr_rc,(unsigned)audit->bw_level_num,
            (unsigned)audit->ddr_cmds_num,(unsigned)audit->ddr_wait_bitmask,
            (unsigned)audit->cnoc_cmds_num,(unsigned)audit->cnoc_wait_bitmask,
            (unsigned)audit->sh0_vote_max,(unsigned)audit->mc0_vote_max,
            (unsigned)audit->acv_vote_max);
    }
    IOLog("GIULIA GPU CMDDB: result=%s tables_valid=%u device_writes=0 acceleration=0\n",
        audit->ok?"ok":"fail",(unsigned)audit->tables_valid);
    int ret=(rc==GG_CMD_DB_OK && audit->ok)?0:1;
    IOFree(bw,sizeof(*bw));
    IOFree(perf,sizeof(*perf));
    IOFree(audit,sizeof(*audit));
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(mem);
    return ret;
}

/* Explicit read-only COM7 command `gpu.gmu.probe`: gated on
 * firmware_power_prepared == 1, reads SM8650 GPUCC/SMMU/GMU status registers
 * and verifies 19.2 MHz GMU_ALWAYS_ON_COUNTER ticking over 1 ms via ESR.ISV=1
 * non-writeback ldr inline asm. Performs zero device writes. */
int GiuliaGPU::gmuProbeCommand()
{
    if(!hostPrepared || mode<3 || firmwarePowerState!=GGPH_PREPARED) {
        IOLog("GIULIA GPU GMU PROBE: rejected reason=power-not-prepared mode=%u prepared=%u host_prepared=%u\n",
            mode,(unsigned)(firmwarePowerState==GGPH_PREPARED),(unsigned)hostPrepared);
        return 1;
    }
    struct gg_g3_probe_ctx ctx={this,NULL,NULL};
    struct gg_g3_probe_io io={&ctx,gmuProbeRead,gmuProbeDelay};
    struct gg_g3_probe_report report;
    gg_g3_gmu_probe(&io,&report);
    OSSafeReleaseNULL(ctx.gmuRoMap);
    OSSafeReleaseNULL(ctx.gmuRoMemory);

    IOLog("GIULIA GPU GMU PROBE: stage=%s valid_fields=%#x power_prepared=1 smmu_active=%u device_writes=0\n",
        gg_g3_stage_name(report.stage),(unsigned)report.valid_fields,(unsigned)smmuActive);
    if(report.valid_fields&(1u<<GG_G3_F_PLL1_MODE)) {
        IOLog("GIULIA GPU GMU PROBE: gcc_cfg=%#x cx_gdsc=%#x cx_hw=%#x gx_gdsc=%#x pll1=%#x\n",
            (unsigned)report.gcc_cfg,(unsigned)report.cx_gdsc,(unsigned)report.cx_hw,
            (unsigned)report.gx_gdsc,(unsigned)report.pll1_mode);
    }
    if(report.valid_fields&(1u<<GG_G3_F_SMMU_CLK)) {
        IOLog("GIULIA GPU GMU PROBE: gmu_rcg_cmd=%#x gmu_rcg_cfg=%#x gmu_cbcr=%#x hub_cbcr=%#x hub_rcg_cfg=%#x smmu_clk=%#x\n",
            (unsigned)report.gmu_rcg_cmd,(unsigned)report.gmu_rcg_cfg,
            (unsigned)report.gmu_cbcr,(unsigned)report.hub_cbcr,
            (unsigned)report.hub_rcg_cfg,(unsigned)report.smmu_clk);
    }
    if(report.valid_fields&(1u<<GG_G3_F_SMMU_GFSR)) {
        IOLog("GIULIA GPU GMU PROBE: smmu_scr0=%#x smmu_id0=%#x smmu_id1=%#x smmu_id2=%#x smmu_gfsr=%#x\n",
            (unsigned)report.smmu_scr0,(unsigned)report.smmu_id0,(unsigned)report.smmu_id1,
            (unsigned)report.smmu_id2,(unsigned)report.smmu_gfsr);
    }
    if(report.valid_fields&(1u<<GG_G3_F_HFI_STATUS)) {
        IOLog("GIULIA GPU GMU PROBE: sysreset=%#x fw_init=%#x hfi_status=%#x gx_pwr_clk=%#x\n",
            (unsigned)report.cm3_sysreset,(unsigned)report.fw_init_result,
            (unsigned)report.hfi_ctrl_status,(unsigned)report.gx_pwr_clk_status);
    }
    if((report.valid_fields&(1u<<GG_G3_F_AON_BEFORE)) && (report.valid_fields&(1u<<GG_G3_F_AON_AFTER))) {
        IOLog("GIULIA GPU GMU PROBE: aon_before=%#llx aon_after=%#llx aon_delta=%llu ticking=%u\n",
            (unsigned long long)report.aon_before,(unsigned long long)report.aon_after,
            (unsigned long long)report.aon_delta,(unsigned)report.aon_ticking);
    }
    if(report.compared) {
        IOLog("GIULIA GPU GMU PROBE: blocked stage=%s address=%#x expected=%#x observed=%#x mask=%#x later_windows_skipped=1\n",
            gg_g3_stage_name(report.stage),
            (unsigned)(gg_g3_window_base(report.window)+report.offset),
            (unsigned)report.expected,(unsigned)report.observed,(unsigned)report.mask);
    } else if(report.stage==(uint32_t)GG_G3_STAGE_IO_ERROR) {
        IOLog("GIULIA GPU GMU PROBE: io_error window=%u offset=%#x native_code=%d observed=%#x\n",
            (unsigned)report.window,(unsigned)report.offset,report.io_error,(unsigned)report.observed);
    }
    IOLog("GIULIA GPU GMU PROBE: result=%s reset_held=%u smmu_id_ok=%u gmu_rcg_625=%u aon_ticking=%u device_writes=0 acceleration=0\n",
        report.stage==(uint32_t)GG_G3_STAGE_PROBED?"ok":"fail",
        (unsigned)report.reset_held,(unsigned)report.smmu_id_ok,
        (unsigned)report.gmu_rcg_625,(unsigned)report.aon_ticking);
    return report.stage==(uint32_t)GG_G3_STAGE_PROBED?0:1;
}

static __attribute__((noinline)) void a750MmioWrite32(uintptr_t address,uint32_t value)
{
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]" : : "r"(value), "r"(address) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    *(volatile uint32_t *)address=value;
    __sync_synchronize();
#endif
}

static __attribute__((noinline)) uint64_t a750MmioRead64(uintptr_t address)
{
    uint64_t value;
#if defined(__aarch64__)
    __asm__ volatile("ldr %0, [%1]" : "=r"(value) : "r"(address) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    value=*(volatile uint64_t *)address;
    __sync_synchronize();
#endif
    return value;
}

static __attribute__((noinline)) void a750MmioWrite64(uintptr_t address,uint64_t value)
{
#if defined(__aarch64__)
    __asm__ volatile("str %0, [%1]" : : "r"(value), "r"(address) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    *(volatile uint64_t *)address=value;
    __sync_synchronize();
#endif
}

struct gg_a750_io_ctx {
    GiuliaGPU *self;
    IOMemoryDescriptor *mem[GG_A750_WINDOWS];
    IOMemoryMap *map[GG_A750_WINDOWS];
    struct gg_a750_ops ops;
};

static bool a750WindowBounds(unsigned window,uint64_t *base,uint32_t *bytes)
{
    static const uint32_t bases[GG_A750_WINDOWS]={
        GG_A750_GCC_BASE,GG_A750_GPUCC_BASE,GG_A750_SMMU_BASE,
        GG_A750_GMU_BASE,GG_A750_RSCC_BASE,GG_A750_PDC_BASE,GG_A750_GPU_BASE
    };
    static const uint32_t sizes[GG_A750_WINDOWS]={
        GG_A750_GCC_BYTES,GG_A750_GPUCC_BYTES,GG_A750_SMMU_BYTES,
        GG_A750_GMU_BYTES,GG_A750_RSCC_BYTES,GG_A750_PDC_BYTES,GG_A750_GPU_BYTES
    };
    if(window>=(unsigned)GG_A750_WINDOWS)return false;
    *base=(uint64_t)bases[window];
    *bytes=sizes[window];
    return true;
}

static uintptr_t a750EnsureWindow(struct gg_a750_io_ctx *ctx,unsigned window,uint32_t offset,uint32_t width)
{
    uint64_t phys=0;
    uint32_t bytes=0;
    if(!ctx || !a750WindowBounds(window,&phys,&bytes))return 0;
    if((offset&(width-1u)) || offset>bytes-width)return 0;
    if(!ctx->map[window]) {
        if(!ctx->mem[window])
            ctx->mem[window]=IOMemoryDescriptor::withPhysicalAddress(phys,(IOByteCount)bytes,kIODirectionInOut);
        if(!ctx->mem[window])return 0;
        ctx->map[window]=ctx->mem[window]->map(kIOMapInhibitCache);
        if(!ctx->map[window])return 0;
    }
    uintptr_t va=(uintptr_t)ctx->map[window]->getVirtualAddress();
    return va?(va+(size_t)offset):0;
}

int GiuliaGPU::a750Read32(void *cookie,unsigned window,uint32_t offset,uint32_t *value)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx || !value)return 1;
    addr=a750EnsureWindow(ctx,window,offset,4u);
    if(!addr)return 1;
    *value=gmuProbeMmioRead32(addr);
    return 0;
}

int GiuliaGPU::a750Write32(void *cookie,unsigned window,uint32_t offset,uint32_t value)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx)return 1;
    addr=a750EnsureWindow(ctx,window,offset,4u);
    if(!addr)return 1;
    a750MmioWrite32(addr,value);
    return 0;
}

int GiuliaGPU::a750Read64(void *cookie,unsigned window,uint32_t offset,uint64_t *value)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx || !value)return 1;
    addr=a750EnsureWindow(ctx,window,offset,8u);
    if(!addr)return 1;
    *value=a750MmioRead64(addr);
    return 0;
}

int GiuliaGPU::a750Write64(void *cookie,unsigned window,uint32_t offset,uint64_t value)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx)return 1;
    addr=a750EnsureWindow(ctx,window,offset,8u);
    if(!addr)return 1;
    a750MmioWrite64(addr,value);
    return 0;
}

int GiuliaGPU::a750Barrier(void *cookie)
{
    (void)cookie;
    gmuProbeBarrier();
    return 0;
}

int GiuliaGPU::a750DelayUs(void *cookie,unsigned us)
{
    (void)cookie;
    if(!us || us>1000u)return 1;
    IODelay(us);
    return 0;
}

int GiuliaGPU::a750ScmCall(void *cookie,struct ggs_regs *r)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    return (ctx && ctx->self)?GiuliaGPU::platformScmCall(ctx->self,r):1;
}

int GiuliaGPU::a750ScmDelay(void *cookie,unsigned ms)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    return (ctx && ctx->self)?GiuliaGPU::platformScmDelay(ctx->self,ms):1;
}

int GiuliaGPU::a750ScmPrereq(void *cookie,unsigned)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    uint32_t rst=0u,gfsr=0u;
    if(!ctx || !ctx->self || ctx->self->gmuFaulted)return 0;
    if(a750Read32(ctx,GG_A750_WIN_SMMU,GG_A750_SMMU_GFSR,&gfsr) || gfsr!=0u)return 0;
    if(gg_a750_gmu_rd(&ctx->ops,GG_A750_W_CM3_SYSRESET,&rst) || rst!=1u)return 0;
    return 1;
}

int GiuliaGPU::a750ScmGpuInit(void *cookie,int *scm_rc)
{
    struct gg_a750_io_ctx *ctx=(struct gg_a750_io_ctx *)cookie;
    if(!ctx || !ctx->self || !scm_rc)return 1;
    const struct ggs_ops sops={ctx,a750ScmCall,a750ScmDelay,a750ScmPrereq};
    int code=ggs_run(&sops,&ctx->self->scmState,GGS_INIT);
    *scm_rc=code;
    return (code==GGS_OK || code==GGS_ALREADY_INITIALIZED)?0:code;
}

int GiuliaGPU::a750CachePublish(void *cookie,const void *ptr,size_t bytes)
{
    (void)cookie;
    return giulia_gpu_cache_publish(ptr,bytes);
}

/* Explicit opt-in COM7 command `gpu.a750.start`: gated on giulia_debug=1,
 * mode>=3, firmware_power_prepared==1, and prepared host RAM/firmware.
 * Runs the SM8650 Adreno 750v2 G3-LIVE sequence: PLL1/GMU RCG 625 MHz ->
 * SMMU CB2/CB0 -> TCM load + 3-queue legacy HFI -> SCM GPU_INIT_REGS ->
 * PDC/RSCC/GMU CX config -> CM3_SYSRESET=0 -> FW/HFI ready -> 5 HFI ACKs ->
 * OOB_GPU wake & GX_ON proof. Zero automatic boot writes. */
int GiuliaGPU::a750StartCommand()
{
    int debug=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !tableMemory || !gpuTableMemory ||
       mode<3 || firmwarePowerState!=GGPH_PREPARED ||
       hfiIndex+2u>=GG_FW_MAX_BLOCKS || !allocations[hfiIndex] ||
       !allocations[hfiIndex+1u] || !allocations[hfiIndex+2u]) {
        IOLog("GIULIA GPU A750: rejected reason=power-or-host-not-prepared mode=%u prepared=%u host=%u fw=%u\n",
            mode,(unsigned)(firmwarePowerState==GGPH_PREPARED),(unsigned)hostPrepared,(unsigned)firmwareVerified);
        return 1;
    }
    if(gmuActive || gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750: rejected reason=already-started-or-quarantined started=%u faulted=%u poisoned=%u\n",
            (unsigned)gmuActive,(unsigned)gmuFaulted,(unsigned)platformPoisoned);
        return 1;
    }

    struct gg_pack pack;
    if(!gg_pack_open((const void *)(uintptr_t)firmwareMap->getVirtualAddress(),GG_FIRMWARE_PACK_BYTES,&pack)) {
        IOLog("GIULIA GPU A750: result=fail phase=preflight err=4 sub=0 rolled_back=0 smmu_active=0 gmu_started=0 gx_on=0 acceleration=0\n");
        return 1;
    }

    IOMemoryDescriptor *cdbMem=IOMemoryDescriptor::withPhysicalAddress(
        (uint64_t)GG_CMD_DB_PHYS_ADDR,(uint64_t)GG_CMD_DB_MAX_BYTES,kIODirectionIn);
    IOMemoryMap *cdbMap=cdbMem?cdbMem->map(kIOMapReadOnly|kIOMapWriteCombineCache):NULL;
    if(!cdbMem || !cdbMap || !(uintptr_t)cdbMap->getVirtualAddress()) {
        IOLog("GIULIA GPU A750: result=fail phase=preflight err=3 sub=0 rolled_back=0 smmu_active=0 gmu_started=0 gx_on=0 acceleration=0\n");
        OSSafeReleaseNULL(cdbMap);
        OSSafeReleaseNULL(cdbMem);
        return 1;
    }

    /* Allocate one 16 KiB Normal-NC zeroed page for SMMU global PRR marker */
    IOBufferMemoryDescriptor *prrMem=gpuAllocateHostMemory(0x4000,true);
    IOByteCount prrSpan=0;
    uint64_t prrPA=prrMem?prrMem->getPhysicalSegment(0,&prrSpan,kIOMemoryMapperNone):0;
    void *prrCpu=prrMem?prrMem->getBytesNoCopy():NULL;
    if(!prrMem || !gpuHostRangeValid(prrCpu,prrPA,prrSpan,0x4000)) {
        IOLog("GIULIA GPU A750: result=fail phase=preflight err=7 sub=0 rolled_back=0 smmu_active=0 gmu_started=0 gx_on=0 acceleration=0\n");
        OSSafeReleaseNULL(prrMem);
        OSSafeReleaseNULL(cdbMap);
        OSSafeReleaseNULL(cdbMem);
        return 1;
    }
    memset(prrCpu,0,0x4000);
    if(!giulia_gpu_cache_publish(prrCpu,0x4000) ||
       !giulia_gpu_cache_publish(tableMemory->getBytesNoCopy(),(size_t)tableMemory->getLength()) ||
       !giulia_gpu_cache_publish(gpuTableMemory->getBytesNoCopy(),(size_t)gpuTableMemory->getLength())) {
        IOLog("GIULIA GPU A750: result=fail phase=preflight err=5 sub=0 rolled_back=0 smmu_active=0 gmu_started=0 gx_on=0 acceleration=0\n");
        OSSafeReleaseNULL(prrMem);
        OSSafeReleaseNULL(cdbMap);
        OSSafeReleaseNULL(cdbMem);
        return 1;
    }

    struct gg_a750_result *res=(struct gg_a750_result *)IOMalloc(sizeof(*res));
    struct gg_fw_block *scratch=(struct gg_fw_block *)IOMalloc(sizeof(*scratch)*GG_FW_MAX_BLOCKS);
    struct ggl_hfi_msg_perf_table *perfV1=(struct ggl_hfi_msg_perf_table *)IOMalloc(sizeof(*perfV1));
    struct ggl_hfi_msg_perf_table_v2 *perfV2=(struct ggl_hfi_msg_perf_table_v2 *)IOMalloc(sizeof(*perfV2));
    struct ggl_hfi_msg_bw_table *bw=(struct ggl_hfi_msg_bw_table *)IOMalloc(sizeof(*bw));
    if(!res || !scratch || !perfV1 || !perfV2 || !bw) {
        IOLog("GIULIA GPU A750: result=fail phase=preflight err=1 sub=0 rolled_back=0 smmu_active=0 gmu_started=0 gx_on=0 acceleration=0\n");
        if(bw)IOFree(bw,sizeof(*bw));
        if(perfV2)IOFree(perfV2,sizeof(*perfV2));
        if(perfV1)IOFree(perfV1,sizeof(*perfV1));
        if(scratch)IOFree(scratch,sizeof(*scratch)*GG_FW_MAX_BLOCKS);
        if(res)IOFree(res,sizeof(*res));
        OSSafeReleaseNULL(prrMem);
        OSSafeReleaseNULL(cdbMap);
        OSSafeReleaseNULL(cdbMem);
        return 1;
    }

    /* Pin service & all owned DMA tables/buffers until reboot before device writes */
    if(!manualMemoryPinned) {
        manualMemoryPinned=true;
        retain();
    }

    /* Zero and publish GMU LOG & VRB buffers prior to GMU cold boot */
    void *logCpu=allocations[hfiIndex+1u]->getBytesNoCopy();
    void *vrbCpu=allocations[hfiIndex+2u]->getBytesNoCopy();
    if(logCpu) {
        memset(logCpu,0,GGH_LOG_BYTES);
        (void)giulia_gpu_cache_publish(logCpu,GGH_LOG_BYTES);
    }
    if(vrbCpu) {
        memset(vrbCpu,0,GGH_VRB_BYTES);
        (void)giulia_gpu_cache_publish(vrbCpu,GGH_VRB_BYTES);
    }

    struct gg_a750_io_ctx ctx;
    memset(&ctx,0,sizeof(ctx));
    ctx.self=this;
    ctx.ops.cookie=&ctx;
    ctx.ops.read32=a750Read32;
    ctx.ops.write32=a750Write32;
    ctx.ops.read64=a750Read64;
    ctx.ops.write64=a750Write64;
    ctx.ops.barrier=a750Barrier;
    ctx.ops.delay_us=a750DelayUs;
    ctx.ops.scm_gpu_init=a750ScmGpuInit;
    ctx.ops.cache_publish=a750CachePublish;

    struct gg_a750_config cfg;
    memset(&cfg,0,sizeof(cfg));
    cfg.gmu_root_pa=gmuRoot;
    cfg.gpu_root_pa=gpuRoot;
    cfg.prr_page_pa=prrPA;
    cfg.hfi_cpu=allocations[hfiIndex]->getBytesNoCopy();
    cfg.hfi_bytes=GGH_BYTES;
    cfg.hfi_iova=GGH_IOVA;
    cfg.log_iova=GGH_LOG_IOVA;
    cfg.log_bytes=GGH_LOG_BYTES;
    cfg.vrb_iova=GGH_VRB_IOVA;
    cfg.gmu_fw=pack.asset[0].data;
    cfg.gmu_fw_bytes=(size_t)pack.asset[0].size;
    cfg.cmd_db=(const void *)(uintptr_t)cdbMap->getVirtualAddress();
    cfg.cmd_db_bytes=(size_t)GG_CMD_DB_MAX_BYTES;

    gmuProbeBarrier();
    int rc=gg_a750_start(&ctx.ops,&cfg,res,scratch,GG_FW_MAX_BLOCKS,perfV1,perfV2,bw);

    for(unsigned w=0;w<(unsigned)GG_A750_WINDOWS;++w) {
        OSSafeReleaseNULL(ctx.map[w]);
        OSSafeReleaseNULL(ctx.mem[w]);
    }
    OSSafeReleaseNULL(cdbMap);
    OSSafeReleaseNULL(cdbMem);
    /* Only release PRR page if we failed before SMMU PRR registers were written */
    if(!res->prr_written)
        OSSafeReleaseNULL(prrMem);

    if(res->smmu_active)smmuActive=true;
    if(rc==GG_A750_OK) {
        gmuActive=true;
        hardwareReady=true;
        gmuState.loaded=1;
        gmuState.reset_released=1;
        gmuState.fw_ready=1;
        gmuState.hfi_ready=1;
        gmuLoadCalls++;
        gmuStartCalls++;
    } else if(res->rolled_back || res->phase>=(uint32_t)GG_A750_PH_CM3_START) {
        gmuFaulted=true;
        hardwareReady=false;
    }

    IOLog("GIULIA GPU A750: clock switched=%u pll1=%#x->%#x rcg_cfg=%#x->%#x\n",
        (unsigned)res->clock_switched,(unsigned)res->pll1_mode_before,(unsigned)res->pll1_mode_after,
        (unsigned)res->gmu_rcg_cfg_before,(unsigned)res->gmu_rcg_cfg_after);
    IOLog("GIULIA GPU A750: smmu active=%u gmu_root=%#llx gpu_root=%#llx prr=%#llx gfsr=%#x cb2=%#x cb0=%#x\n",
        (unsigned)res->smmu_active,(unsigned long long)gmuRoot,(unsigned long long)gpuRoot,
        (unsigned long long)prrPA,(unsigned)res->smmu_gfsr,(unsigned)res->cb2_fsr,(unsigned)res->cb0_fsr);
    IOLog("GIULIA GPU A750: tcm dwords=%u ver_core=%#x ver_pwr=%#x ver_hfi=%#x scm_rc=%d\n",
        (unsigned)res->tcm_dwords,(unsigned)res->ver_core,(unsigned)res->ver_power,
        (unsigned)res->ver_hfi,res->scm_rc);
    IOLog("GIULIA GPU A750: cm3 fw_init=%#x hfi_status=%#x irq=%#x ao_irq=%#x\n",
        (unsigned)res->fw_init_result,(unsigned)res->hfi_ctrl_status,
        (unsigned)res->gmu_irq_info,(unsigned)res->ao_irq_status);
    IOLog("GIULIA GPU A750: hfi perf_id=%u acks=%#x err=%#x/%#x/%#x/%#x/%#x dbg=%u\n",
        (unsigned)res->perf_msg_id,(unsigned)res->acks_ok,
        (unsigned)res->perf_ack_err,(unsigned)res->bw_ack_err,
        (unsigned)res->core_start_ack_err,(unsigned)res->start_ack_err,
        (unsigned)res->vote_ack_err,(unsigned)res->dbg_drained);
    IOLog("GIULIA GPU A750: gx oob=%u gx_on=%u gdsc=%#x->%#x pwr_clk=%#x->%#x fence=%#x rbbm=%#x(valid=%u)\n",
        (unsigned)res->oob_ack_ok,(unsigned)res->gx_on,
        (unsigned)res->gx_gdsc_before,(unsigned)res->gx_gdsc_after,
        (unsigned)res->gx_pwr_clk_before,(unsigned)res->gx_pwr_clk_after,
        (unsigned)res->ahb_fence_ctrl,(unsigned)res->rbbm_status,(unsigned)res->rbbm_status_valid);
    IOLog("GIULIA GPU A750: result=%s phase=%s err=%d sub=%d rolled_back=%u smmu_active=%u gmu_started=%u gx_on=%u acceleration=0\n",
        rc==GG_A750_OK?"ok":"fail",gg_a750_phase_name(res->phase),
        res->error,res->sub_error,(unsigned)res->rolled_back,
        (unsigned)smmuActive,(unsigned)gmuActive,(unsigned)res->gx_on);

    IOFree(bw,sizeof(*bw));
    IOFree(perfV2,sizeof(*perfV2));
    IOFree(perfV1,sizeof(*perfV1));
    IOFree(scratch,sizeof(*scratch)*GG_FW_MAX_BLOCKS);
    IOFree(res,sizeof(*res));
    return rc==GG_A750_OK?0:1;
}

struct gg_a750_ring_io_ctx {
    GiuliaGPU *self;
    IOMemoryDescriptor *mem[GG_A750_RING_WINDOWS];
    IOMemoryMap *map[GG_A750_RING_WINDOWS];
    const void *zapFw;
    size_t zapFwBytes;
};

static bool a750RingWindowBounds(unsigned window,uint64_t *base,uint32_t *bytes)
{
    static const uint32_t bases[GG_A750_RING_WINDOWS]={
        GG_A750_RING_GPU_BASE,GG_A750_RING_GMU_BASE,GG_A750_RING_SMMU_BASE
    };
    static const uint32_t sizes[GG_A750_RING_WINDOWS]={
        GG_A750_RING_GPU_BYTES,GG_A750_RING_GMU_BYTES,GG_A750_RING_SMMU_BYTES
    };
    if(window>=(unsigned)GG_A750_RING_WINDOWS)return false;
    *base=(uint64_t)bases[window];
    *bytes=sizes[window];
    return true;
}

static uintptr_t a750RingEnsureWindow(struct gg_a750_ring_io_ctx *ctx,unsigned window,
                                      uint32_t offset,uint32_t width)
{
    uint64_t phys=0;
    uint32_t bytes=0;
    if(!ctx || !a750RingWindowBounds(window,&phys,&bytes))return 0;
    if((offset&(width-1u)) || offset>bytes-width)return 0;
    if(!ctx->map[window]) {
        if(!ctx->mem[window])
            ctx->mem[window]=IOMemoryDescriptor::withPhysicalAddress(phys,(IOByteCount)bytes,kIODirectionInOut);
        if(!ctx->mem[window])return 0;
        ctx->map[window]=ctx->mem[window]->map(kIOMapInhibitCache);
        if(!ctx->map[window])return 0;
    }
    uintptr_t va=(uintptr_t)ctx->map[window]->getVirtualAddress();
    return va?(va+(size_t)offset):0;
}

int GiuliaGPU::a750RingRead32(void *cookie,unsigned window,uint32_t offset,uint32_t *value)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx || !value)return 1;
    addr=a750RingEnsureWindow(ctx,window,offset,4u);
    if(!addr)return 1;
    *value=gmuProbeMmioRead32(addr);
    return 0;
}

int GiuliaGPU::a750RingWrite32(void *cookie,unsigned window,uint32_t offset,uint32_t value)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx)return 1;
    addr=a750RingEnsureWindow(ctx,window,offset,4u);
    if(!addr)return 1;
    a750MmioWrite32(addr,value);
    return 0;
}

int GiuliaGPU::a750RingRead64(void *cookie,unsigned window,uint32_t offset,uint64_t *value)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx || !value)return 1;
    addr=a750RingEnsureWindow(ctx,window,offset,8u);
    if(!addr)return 1;
    *value=a750MmioRead64(addr);
    return 0;
}

int GiuliaGPU::a750RingWrite64(void *cookie,unsigned window,uint32_t offset,uint64_t value)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    uintptr_t addr;
    if(!ctx)return 1;
    addr=a750RingEnsureWindow(ctx,window,offset,8u);
    if(!addr)return 1;
    a750MmioWrite64(addr,value);
    return 0;
}

static int a750RingScmExec(struct ggs_state *scm,const struct ggs_ops *sops,
                           uint32_t fn,uint32_t info,uint64_t a0,uint64_t a1,uint64_t a2,uint64_t a3,
                           bool check_a1_zero)
{
    struct ggs_regs frame;
    memset(&frame,0,sizeof(frame));
    frame.x[0]=fn;
    frame.x[1]=info;
    frame.x[2]=a0;
    frame.x[3]=a1;
    frame.x[4]=a2;
    frame.x[5]=a3;
    gmuProbeBarrier();
    int code=ggs_exchange_frame(sops,scm,&frame);
    if(code)return code;
    if(check_a1_zero && scm->last_output.x[1]!=0u)return GGS_SECURE_ERROR;
    return GGS_OK;
}

void GiuliaGPU::a750RingCheckpoint(void *,const char *stage,uint32_t a,uint32_t b)
{
    IOLog("GIULIA GPU A750 RING: step=%s a=%#x b=%#x\n",stage?stage:"?",(unsigned)a,(unsigned)b);
    IOSleep(15);
}

int GiuliaGPU::a750RingSmmuAperture(void *cookie,int *scm_rc)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    if(!ctx || !ctx->self || !scm_rc)return 1;
    *scm_rc=0;
    const struct ggs_ops sops={ctx->self,GiuliaGPU::platformScmCall,GiuliaGPU::platformScmDelay,NULL};
    int rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000601u,1u,0x02000c1bu,0u,0u,0u,false);
    if(rc || ctx->self->scmState.last_output.x[1]==0u) {
        *scm_rc=rc?rc:(int)GGS_UNAVAILABLE;
        return *scm_rc;
    }
    rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000c1bu,4u,
        0xffff0000u,0xffffffffu,0xffffffffu,0xffffffffu,false);
    *scm_rc=rc;
    return rc;
}

int GiuliaGPU::a750RingZapLoad(void *cookie,int *zap_rc)
{
    struct gg_a750_ring_io_ctx *ctx=(struct gg_a750_ring_io_ctx *)cookie;
    if(!ctx || !ctx->self || !zap_rc)return 1;
    *zap_rc=0;
    if(ctx->self->zapAuthenticated)return 0;
    struct ggs_zap_plan plan;
    if(!ctx->zapFw || !ggs_zap_plan(ctx->zapFw,ctx->zapFwBytes,&plan)) {
        *zap_rc=GG_A750_RING_ERR_ZAP_META;
        return GG_A750_RING_ERR_ZAP_META;
    }
    const struct ggs_ops sops={ctx->self,GiuliaGPU::platformScmCall,GiuliaGPU::platformScmDelay,NULL};
    static const uint32_t availIds[3]={0x02000201u,0x02000202u,0x02000205u};
    for(unsigned i=0u;i<3u;++i) {
        int rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000601u,1u,availIds[i],0u,0u,0u,false);
        if(rc || ctx->self->scmState.last_output.x[1]==0u) {
            *zap_rc=rc?rc:(int)GGS_UNAVAILABLE;
            return *zap_rc;
        }
    }
    IOBufferMemoryDescriptor *metaMem=gpuAllocateHostMemory(0x4000u,true);
    IOByteCount metaSpan=0;
    uint64_t metaPA=metaMem?metaMem->getPhysicalSegment(0,&metaSpan,kIOMemoryMapperNone):0;
    void *metaCpu=metaMem?metaMem->getBytesNoCopy():NULL;
    if(!metaMem || !gpuHostRangeValid(metaCpu,metaPA,metaSpan,0x4000u)) {
        OSSafeReleaseNULL(metaMem);
        *zap_rc=GG_A750_RING_ERR_IO;
        return GG_A750_RING_ERR_IO;
    }
    memset(metaCpu,0,0x4000u);
    memcpy(metaCpu,ctx->zapFw,plan.metadata_header);
    memcpy((uint8_t *)metaCpu+plan.metadata_header,(const uint8_t *)ctx->zapFw+plan.hash_offset,plan.hash_bytes);
    if(!giulia_gpu_cache_publish(metaCpu,0x4000u)) {
        OSSafeReleaseNULL(metaMem);
        *zap_rc=GG_A750_RING_ERR_IO;
        return GG_A750_RING_ERR_IO;
    }
    a750RingCheckpoint(NULL,"zap_init_img",13u,(uint32_t)(metaPA&0xffffffffu));
    int rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000201u,0x82u,13u,metaPA,0u,0u,true);
    OSSafeReleaseNULL(metaMem);
    if(rc) { *zap_rc=rc; return rc; }

    uint64_t alignedMem=((uint64_t)plan.memory_bytes+4095u)&~(uint64_t)4095u;
    if(!alignedMem || alignedMem>(uint64_t)GGL_ZAP_CARVEOUT_BYTES) {
        *zap_rc=GG_A750_RING_ERR_ZAP_META;
        return GG_A750_RING_ERR_ZAP_META;
    }
    a750RingCheckpoint(NULL,"zap_mem_setup",(uint32_t)GGL_ZAP_CARVEOUT_PHYS,(uint32_t)alignedMem);
    rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000202u,3u,13u,(uint64_t)GGL_ZAP_CARVEOUT_PHYS,alignedMem,0u,true);
    if(rc) { *zap_rc=rc; return rc; }

    a750RingCheckpoint(NULL,"zap_copy_begin",plan.load_bytes,plan.memory_bytes);
    IOMemoryDescriptor *zapDesc=IOMemoryDescriptor::withPhysicalAddress(
        (uint64_t)GGL_ZAP_CARVEOUT_PHYS,(IOByteCount)alignedMem,kIODirectionInOut);
    IOMemoryMap *zapMap=zapDesc?zapDesc->map(kIOMapWriteCombineCache):NULL;
    uint8_t *dst=zapMap?(uint8_t *)(uintptr_t)zapMap->getVirtualAddress():NULL;
    if(!zapDesc || !zapMap || !dst) {
        OSSafeReleaseNULL(zapMap);
        OSSafeReleaseNULL(zapDesc);
        *zap_rc=GG_A750_RING_ERR_IO;
        return GG_A750_RING_ERR_IO;
    }
    memcpy(dst,(const uint8_t *)ctx->zapFw+plan.load_offset,plan.load_bytes);
    if(plan.memory_bytes>plan.load_bytes)
        memset(dst+plan.load_bytes,0,plan.memory_bytes-plan.load_bytes);
    bool published=giulia_gpu_cache_publish(dst,(size_t)alignedMem)!=0;
    gmuProbeBarrier();
    OSSafeReleaseNULL(zapMap);
    OSSafeReleaseNULL(zapDesc);
    if(!published) { *zap_rc=GG_A750_RING_ERR_IO; return GG_A750_RING_ERR_IO; }

    a750RingCheckpoint(NULL,"zap_auth_reset",13u,(uint32_t)alignedMem);
    rc=a750RingScmExec(&ctx->self->scmState,&sops,0x42000205u,1u,13u,0u,0u,0u,true);
    if(rc) { *zap_rc=rc; return rc; }

    ctx->self->zapAuthenticated=true;
    *zap_rc=0;
    return 0;
}

/* Explicit opt-in COM7 command `gpu.a750.ring`: Milestone G4 hardware proof.
 * Gated on giulia_debug=1, mode>=3, firmware_power_prepared==1, gmuActive==1,
 * smmuActive==1, and !gmuFaulted. Zero automatic boot writes. */
int GiuliaGPU::a750RingCommand()
{
    int debug=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 RING: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode<3 || firmwarePowerState!=GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 RING: rejected reason=power-or-host-not-prepared mode=%u prep=%u host=%u fw=%u\n",
            mode,(unsigned)(firmwarePowerState==GGPH_PREPARED),(unsigned)hostPrepared,(unsigned)firmwareVerified);
        return 1;
    }
    if(!gmuActive || !smmuActive || gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 RING: rejected reason=gmu-or-smmu-not-ready gmu=%u smmu=%u flt=%u psn=%u\n",
            (unsigned)gmuActive,(unsigned)smmuActive,(unsigned)gmuFaulted,(unsigned)platformPoisoned);
        return 1;
    }
    if(isLiveOnline()) {
        IOLog("GIULIA GPU A750 RING: rejected reason=already-online-use-offline-first\n");
        return 1;
    }

    a750RingCheckpoint(NULL,"enter",mode,(uint32_t)(gpuRoot&0xffffffffu));

    struct gg_pack pack;
    if(!gg_pack_open((const void *)(uintptr_t)firmwareMap->getVirtualAddress(),GG_FIRMWARE_PACK_BYTES,&pack) ||
       pack.asset[GG_ASSET_SQE].size<=4u || pack.asset[GG_ASSET_AQE].size<=4u) {
        IOLog("GIULIA GPU A750 RING: result=fail phase=preflight err=3 sub=0 halt=0 rb=0 fence_ok=0 acceleration=0\n");
        return 1;
    }

    size_t sqeAlloc=((pack.asset[GG_ASSET_SQE].size-4u)+0x3fffu)&~(size_t)0x3fffu;
    size_t aqeAlloc=((pack.asset[GG_ASSET_AQE].size-4u)+0x3fffu)&~(size_t)0x3fffu;
    if(!sqeAlloc || sqeAlloc>(size_t)GG_A750_RING_MAX_UCODE_BYTES ||
       !aqeAlloc || aqeAlloc>(size_t)GG_A750_RING_MAX_UCODE_BYTES) {
        IOLog("GIULIA GPU A750 RING: result=fail phase=preflight err=3 sub=1 halt=0 rb=0 fence_ok=0 acceleration=0\n");
        return 1;
    }

    IOBufferMemoryDescriptor *tblMem=gpuAllocateHostMemory(GG_A750_RING_TABLE_MIN_BYTES,true);
    IOBufferMemoryDescriptor *sqeMem=gpuAllocateHostMemory(sqeAlloc,true);
    IOBufferMemoryDescriptor *aqeMem=gpuAllocateHostMemory(aqeAlloc,true);
    IOBufferMemoryDescriptor *rb0Mem=gpuAllocateHostMemory(GG_A750_RING_RB0_BYTES,true);
    IOBufferMemoryDescriptor *fncMem=gpuAllocateHostMemory(0x4000u,true);
    struct gg_a750_ring_result *res=(struct gg_a750_ring_result *)IOMalloc(sizeof(*res));

    IOByteCount tblSpan=0,sqeSpan=0,aqeSpan=0,rb0Span=0,fncSpan=0;
    uint64_t tblPA=tblMem?tblMem->getPhysicalSegment(0,&tblSpan,kIOMemoryMapperNone):0;
    uint64_t sqePA=sqeMem?sqeMem->getPhysicalSegment(0,&sqeSpan,kIOMemoryMapperNone):0;
    uint64_t aqePA=aqeMem?aqeMem->getPhysicalSegment(0,&aqeSpan,kIOMemoryMapperNone):0;
    uint64_t rb0PA=rb0Mem?rb0Mem->getPhysicalSegment(0,&rb0Span,kIOMemoryMapperNone):0;
    uint64_t fncPA=fncMem?fncMem->getPhysicalSegment(0,&fncSpan,kIOMemoryMapperNone):0;
    void *tblCpu=tblMem?tblMem->getBytesNoCopy():NULL;
    void *sqeCpu=sqeMem?sqeMem->getBytesNoCopy():NULL;
    void *aqeCpu=aqeMem?aqeMem->getBytesNoCopy():NULL;
    void *rb0Cpu=rb0Mem?rb0Mem->getBytesNoCopy():NULL;
    void *fncCpu=fncMem?fncMem->getBytesNoCopy():NULL;

    if(!res || !tblMem || !sqeMem || !aqeMem || !rb0Mem || !fncMem ||
       !gpuHostRangeValid(tblCpu,tblPA,tblSpan,GG_A750_RING_TABLE_MIN_BYTES) ||
       !gpuHostRangeValid(sqeCpu,sqePA,sqeSpan,sqeAlloc) ||
       !gpuHostRangeValid(aqeCpu,aqePA,aqeSpan,aqeAlloc) ||
       !gpuHostRangeValid(rb0Cpu,rb0PA,rb0Span,GG_A750_RING_RB0_BYTES) ||
       !gpuHostRangeValid(fncCpu,fncPA,fncSpan,0x4000u)) {
        IOLog("GIULIA GPU A750 RING: result=fail phase=preflight err=5 sub=0 halt=0 rb=0 fence_ok=0 acceleration=0\n");
        if(res)IOFree(res,sizeof(*res));
        OSSafeReleaseNULL(fncMem);
        OSSafeReleaseNULL(rb0Mem);
        OSSafeReleaseNULL(aqeMem);
        OSSafeReleaseNULL(sqeMem);
        OSSafeReleaseNULL(tblMem);
        return 1;
    }

    a750RingCheckpoint(NULL,"alloc_ok",(uint32_t)sqeAlloc,(uint32_t)aqeAlloc);

    if(!manualMemoryPinned) {
        manualMemoryPinned=true;
        retain();
    }

    struct gg_a750_ring_io_ctx ctx;
    memset(&ctx,0,sizeof(ctx));
    ctx.self=this;
    ctx.zapFw=pack.asset[GG_ASSET_ZAP].data;
    ctx.zapFwBytes=pack.asset[GG_ASSET_ZAP].size;

    struct gg_a750_ring_ops ops;
    memset(&ops,0,sizeof(ops));
    ops.cookie=&ctx;
    ops.read32=a750RingRead32;
    ops.write32=a750RingWrite32;
    ops.read64=a750RingRead64;
    ops.write64=a750RingWrite64;
    ops.barrier=a750Barrier;
    ops.delay_us=a750DelayUs;
    ops.cache_publish=a750CachePublish;
    ops.zap_load=a750RingZapLoad;
    ops.smmu_aperture=a750RingSmmuAperture;
    ops.checkpoint=a750RingCheckpoint;

    struct gg_a750_ring_config cfg;
    memset(&cfg,0,sizeof(cfg));
    cfg.prev_gpu_root_pa=gpuRoot;
    cfg.table_cpu=tblCpu;
    cfg.table_pa=tblPA;
    cfg.table_bytes=GG_A750_RING_TABLE_MIN_BYTES;
    cfg.sqe_cpu=sqeCpu;
    cfg.sqe_pa=sqePA;
    cfg.sqe_buf_bytes=sqeAlloc;
    cfg.aqe_cpu=aqeCpu;
    cfg.aqe_pa=aqePA;
    cfg.aqe_buf_bytes=aqeAlloc;
    cfg.rb0_cpu=rb0Cpu;
    cfg.rb0_pa=rb0PA;
    cfg.rb0_bytes=GG_A750_RING_RB0_BYTES;
    cfg.fence_cpu=fncCpu;
    cfg.fence_pa=fncPA;
    cfg.fence_bytes=0x4000u;
    cfg.sqe_fw=pack.asset[GG_ASSET_SQE].data;
    cfg.sqe_fw_bytes=pack.asset[GG_ASSET_SQE].size;
    cfg.aqe_fw=pack.asset[GG_ASSET_AQE].data;
    cfg.aqe_fw_bytes=pack.asset[GG_ASSET_AQE].size;
    cfg.zap_fw=pack.asset[GG_ASSET_ZAP].data;
    cfg.zap_fw_bytes=pack.asset[GG_ASSET_ZAP].size;
    cfg.allow_direct_secvid_write=0u;

    gmuProbeBarrier();
    int rc=gg_a750_ring_run(&ops,&cfg,res);

    for(unsigned w=0u;w<(unsigned)GG_A750_RING_WINDOWS;++w) {
        OSSafeReleaseNULL(ctx.map[w]);
        OSSafeReleaseNULL(ctx.mem[w]);
    }
    /* Release transient DMA allocations ONLY when CB0 was never switched or
     * was cleanly restored after confirmed CP idle. Otherwise retain until reboot. */
    if(!res->cb0_switched || res->cb0_restored) {
        OSSafeReleaseNULL(fncMem);
        OSSafeReleaseNULL(rb0Mem);
        OSSafeReleaseNULL(aqeMem);
        OSSafeReleaseNULL(sqeMem);
        OSSafeReleaseNULL(tblMem);
    }

    if(rc!=GG_A750_RING_OK && (res->rolled_back || res->phase>=(uint32_t)GG_A750_RING_PH_CP_SETUP)) {
        gmuFaulted=true;
        hardwareReady=false;
    }

    IOLog("GIULIA GPU A750 RING: map cb0=%u restored=%u tbl=%u leaf=%u sqe=%u aqe=%u sctlr=%#x lpac=%u\n",
        (unsigned)res->cb0_switched,(unsigned)res->cb0_restored,
        (unsigned)res->table_pages,(unsigned)res->leaf_pages,
        (unsigned)res->sqe_payload_bytes,(unsigned)res->aqe_payload_bytes,
        (unsigned)res->cb0_sctlr,(unsigned)res->lpac_sid_routed);
    IOLog("GIULIA GPU A750 RING: cp gx=%u cgc=%u unhalt=%u init=%u zap=%u/%u/%u secvid=%#x->%#x\n",
        (unsigned)res->gx_regs_programmed,(unsigned)res->cgc_txdone,
        (unsigned)res->sqe_unhalted,(unsigned)res->cp_init_done,
        (unsigned)res->zap_plan_valid,(unsigned)res->zap_mode,(unsigned)res->zap_authenticated,
        (unsigned)res->secvid_trust_before,(unsigned)res->secvid_trust_after);
    IOLog("GIULIA GPU A750 RING: rb0 wptr=%u rptr=%u sh=%u fence=%#x(ok=%u) ts=%#x(ok=%u)\n",
        (unsigned)res->wptr_submitted,(unsigned)res->rptr_observed,(unsigned)res->rptr_shadow,
        (unsigned)res->fence_val,(unsigned)res->fence_ok,
        (unsigned)res->event_ts_val,(unsigned)res->event_ts_ok);
    IOLog("GIULIA GPU A750 RING: status rbbm=%#x->%#x r3=%#x irq=%#x cp=%#x flt=%#x prot=%#x pc=%#x\n",
        (unsigned)res->rbbm_status_before,(unsigned)res->rbbm_status_after,
        (unsigned)res->rbbm_status3,(unsigned)res->rbbm_int_0_status,
        (unsigned)res->cp_int_status,(unsigned)res->cp_hw_fault,(unsigned)res->cp_protect_status,
        (unsigned)res->cp_sqe_pc);
    IOLog("GIULIA GPU A750 RING: smmu gfsr=%#x cb0=%#x far=%#llx cb2=%#x op=%#x fsynr=%#x/%#x gfsynr=%#x\n",
        (unsigned)res->smmu_gfsr,(unsigned)res->cb0_fsr,
        (unsigned long long)res->cb0_far,(unsigned)res->cb2_fsr,(unsigned)res->cp_sqe_opcode,
        (unsigned)res->cb0_fsynr0,(unsigned)res->cb0_fsynr1,(unsigned)res->smmu_gfsynr0);
    IOLog("GIULIA GPU A750 RING: gmu pwr=%#x fnc=%#x busy=%#x fw=%#x irq=%#x\n",
        (unsigned)res->gmu_gx_pwr_clk,(unsigned)res->gmu_ahb_fence,
        (unsigned)res->gmu_ao_busy,(unsigned)res->gmu_fw_init,(unsigned)res->gmu_irq_info);
    IOLog("GIULIA GPU A750 RING: result=%s phase=%s err=%d sub=%d halt=%u rb=%u fence_ok=%u acceleration=0\n",
        rc==GG_A750_RING_OK?"ok":"fail",gg_a750_ring_phase_name(res->phase),
        res->error,res->sub_error,(unsigned)res->cp_halted,(unsigned)res->rolled_back,
        (unsigned)res->fence_ok);

    IOFree(res,sizeof(*res));
    return rc==GG_A750_RING_OK?0:1;
}

/* Explicit opt-in COM7 command `gpu.a750.ib1`: Milestone G5A hardware IB1 proof.
 * Double-gated on giulia_debug=1, mode>=3, firmware_power_prepared==1,
 * gmuActive==1, smmuActive==1, and !gmuFaulted. Uses live-verified G4
 * CP_ME_INIT + ZAP PAS 13 bring-up and Wave 9C ggu_submit_ib() to execute
 * a real CP_INDIRECT_BUFFER (0x3f) at 0x400a0000 writing 3 magic dwords to
 * scratch BO 0x400b0000 over CB0 SMMU LPAE tables. Zero automatic boot writes. */
int GiuliaGPU::a750Ib1Command()
{
    int debug=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 IB1: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode<3 || firmwarePowerState!=GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 IB1: rejected reason=power-or-host-not-prepared mode=%u prep=%u host=%u fw=%u\n",
            mode,(unsigned)(firmwarePowerState==GGPH_PREPARED),(unsigned)hostPrepared,(unsigned)firmwareVerified);
        return 1;
    }
    if(!gmuActive || !smmuActive || gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 IB1: rejected reason=gmu-or-smmu-not-ready gmu=%u smmu=%u flt=%u psn=%u\n",
            (unsigned)gmuActive,(unsigned)smmuActive,(unsigned)gmuFaulted,(unsigned)platformPoisoned);
        return 1;
    }
    if(isLiveOnline()) {
        IOLog("GIULIA GPU A750 IB1: rejected reason=already-online-use-offline-first\n");
        return 1;
    }

    a750RingCheckpoint(NULL,"ib1_enter",mode,(uint32_t)(gpuRoot&0xffffffffu));

    struct gg_pack pack;
    if(!gg_pack_open((const void *)(uintptr_t)firmwareMap->getVirtualAddress(),GG_FIRMWARE_PACK_BYTES,&pack) ||
       pack.asset[GG_ASSET_SQE].size<=4u || pack.asset[GG_ASSET_AQE].size<=4u) {
        IOLog("GIULIA GPU A750 IB1: result=fail phase=preflight err=3 sub=0 halt=0 rb=0 fence_ok=0 ib1_ok=0 acceleration=0\n");
        return 1;
    }

    size_t sqeAlloc=((pack.asset[GG_ASSET_SQE].size-4u)+0x3fffu)&~(size_t)0x3fffu;
    size_t aqeAlloc=((pack.asset[GG_ASSET_AQE].size-4u)+0x3fffu)&~(size_t)0x3fffu;
    if(!sqeAlloc || sqeAlloc>(size_t)GG_A750_RING_MAX_UCODE_BYTES ||
       !aqeAlloc || aqeAlloc>(size_t)GG_A750_RING_MAX_UCODE_BYTES) {
        IOLog("GIULIA GPU A750 IB1: result=fail phase=preflight err=3 sub=1 halt=0 rb=0 fence_ok=0 ib1_ok=0 acceleration=0\n");
        return 1;
    }

    IOBufferMemoryDescriptor *tblMem=gpuAllocateHostMemory(GG_A750_RING_TABLE_MIN_BYTES,true);
    IOBufferMemoryDescriptor *sqeMem=gpuAllocateHostMemory(sqeAlloc,true);
    IOBufferMemoryDescriptor *aqeMem=gpuAllocateHostMemory(aqeAlloc,true);
    IOBufferMemoryDescriptor *rb0Mem=gpuAllocateHostMemory(GG_A750_RING_RB0_BYTES,true);
    IOBufferMemoryDescriptor *fncMem=gpuAllocateHostMemory(0x4000u,true);
    IOBufferMemoryDescriptor *ib1Mem=gpuAllocateHostMemory(GG_A750_RING_IB1_BYTES,true);
    IOBufferMemoryDescriptor *scrMem=gpuAllocateHostMemory(GG_A750_RING_SCRATCH_BYTES,true);
    struct gg_a750_ring_result *res=(struct gg_a750_ring_result *)IOMalloc(sizeof(*res));
    struct ggu_context *uabiCtx=(struct ggu_context *)IOMalloc(sizeof(*uabiCtx));

    IOByteCount tblSpan=0,sqeSpan=0,aqeSpan=0,rb0Span=0,fncSpan=0,ib1Span=0,scrSpan=0;
    uint64_t tblPA=tblMem?tblMem->getPhysicalSegment(0,&tblSpan,kIOMemoryMapperNone):0;
    uint64_t sqePA=sqeMem?sqeMem->getPhysicalSegment(0,&sqeSpan,kIOMemoryMapperNone):0;
    uint64_t aqePA=aqeMem?aqeMem->getPhysicalSegment(0,&aqeSpan,kIOMemoryMapperNone):0;
    uint64_t rb0PA=rb0Mem?rb0Mem->getPhysicalSegment(0,&rb0Span,kIOMemoryMapperNone):0;
    uint64_t fncPA=fncMem?fncMem->getPhysicalSegment(0,&fncSpan,kIOMemoryMapperNone):0;
    uint64_t ib1PA=ib1Mem?ib1Mem->getPhysicalSegment(0,&ib1Span,kIOMemoryMapperNone):0;
    uint64_t scrPA=scrMem?scrMem->getPhysicalSegment(0,&scrSpan,kIOMemoryMapperNone):0;
    void *tblCpu=tblMem?tblMem->getBytesNoCopy():NULL;
    void *sqeCpu=sqeMem?sqeMem->getBytesNoCopy():NULL;
    void *aqeCpu=aqeMem?aqeMem->getBytesNoCopy():NULL;
    void *rb0Cpu=rb0Mem?rb0Mem->getBytesNoCopy():NULL;
    void *fncCpu=fncMem?fncMem->getBytesNoCopy():NULL;
    void *ib1Cpu=ib1Mem?ib1Mem->getBytesNoCopy():NULL;
    void *scrCpu=scrMem?scrMem->getBytesNoCopy():NULL;

    if(!res || !uabiCtx || !tblMem || !sqeMem || !aqeMem || !rb0Mem || !fncMem || !ib1Mem || !scrMem ||
       !gpuHostRangeValid(tblCpu,tblPA,tblSpan,GG_A750_RING_TABLE_MIN_BYTES) ||
       !gpuHostRangeValid(sqeCpu,sqePA,sqeSpan,sqeAlloc) ||
       !gpuHostRangeValid(aqeCpu,aqePA,aqeSpan,aqeAlloc) ||
       !gpuHostRangeValid(rb0Cpu,rb0PA,rb0Span,GG_A750_RING_RB0_BYTES) ||
       !gpuHostRangeValid(fncCpu,fncPA,fncSpan,0x4000u) ||
       !gpuHostRangeValid(ib1Cpu,ib1PA,ib1Span,GG_A750_RING_IB1_BYTES) ||
       !gpuHostRangeValid(scrCpu,scrPA,scrSpan,GG_A750_RING_SCRATCH_BYTES)) {
        IOLog("GIULIA GPU A750 IB1: result=fail phase=preflight err=5 sub=0 halt=0 rb=0 fence_ok=0 ib1_ok=0 acceleration=0\n");
        if(uabiCtx)IOFree(uabiCtx,sizeof(*uabiCtx));
        if(res)IOFree(res,sizeof(*res));
        OSSafeReleaseNULL(scrMem);
        OSSafeReleaseNULL(ib1Mem);
        OSSafeReleaseNULL(fncMem);
        OSSafeReleaseNULL(rb0Mem);
        OSSafeReleaseNULL(aqeMem);
        OSSafeReleaseNULL(sqeMem);
        OSSafeReleaseNULL(tblMem);
        return 1;
    }

    a750RingCheckpoint(NULL,"ib1_alloc_ok",(uint32_t)(ib1PA&0xffffffffu),(uint32_t)(scrPA&0xffffffffu));

    if(!manualMemoryPinned) {
        manualMemoryPinned=true;
        retain();
    }

    struct gg_a750_ring_io_ctx ctx;
    memset(&ctx,0,sizeof(ctx));
    ctx.self=this;
    ctx.zapFw=pack.asset[GG_ASSET_ZAP].data;
    ctx.zapFwBytes=pack.asset[GG_ASSET_ZAP].size;

    struct gg_a750_ring_ops ops;
    memset(&ops,0,sizeof(ops));
    ops.cookie=&ctx;
    ops.read32=a750RingRead32;
    ops.write32=a750RingWrite32;
    ops.read64=a750RingRead64;
    ops.write64=a750RingWrite64;
    ops.barrier=a750Barrier;
    ops.delay_us=a750DelayUs;
    ops.cache_publish=a750CachePublish;
    ops.zap_load=a750RingZapLoad;
    ops.smmu_aperture=a750RingSmmuAperture;
    ops.checkpoint=a750RingCheckpoint;

    struct gg_a750_ring_config cfg;
    memset(&cfg,0,sizeof(cfg));
    cfg.prev_gpu_root_pa=gpuRoot;
    cfg.table_cpu=tblCpu;
    cfg.table_pa=tblPA;
    cfg.table_bytes=GG_A750_RING_TABLE_MIN_BYTES;
    cfg.sqe_cpu=sqeCpu;
    cfg.sqe_pa=sqePA;
    cfg.sqe_buf_bytes=sqeAlloc;
    cfg.aqe_cpu=aqeCpu;
    cfg.aqe_pa=aqePA;
    cfg.aqe_buf_bytes=aqeAlloc;
    cfg.rb0_cpu=rb0Cpu;
    cfg.rb0_pa=rb0PA;
    cfg.rb0_bytes=GG_A750_RING_RB0_BYTES;
    cfg.fence_cpu=fncCpu;
    cfg.fence_pa=fncPA;
    cfg.fence_bytes=0x4000u;
    cfg.sqe_fw=pack.asset[GG_ASSET_SQE].data;
    cfg.sqe_fw_bytes=pack.asset[GG_ASSET_SQE].size;
    cfg.aqe_fw=pack.asset[GG_ASSET_AQE].data;
    cfg.aqe_fw_bytes=pack.asset[GG_ASSET_AQE].size;
    cfg.zap_fw=pack.asset[GG_ASSET_ZAP].data;
    cfg.zap_fw_bytes=pack.asset[GG_ASSET_ZAP].size;
    cfg.allow_direct_secvid_write=0u;
    cfg.ib1_enable=1u;
    cfg.ib1_cpu=ib1Cpu;
    cfg.ib1_pa=ib1PA;
    cfg.ib1_bytes=GG_A750_RING_IB1_BYTES;
    cfg.scratch_cpu=scrCpu;
    cfg.scratch_pa=scrPA;
    cfg.scratch_bytes=GG_A750_RING_SCRATCH_BYTES;
    cfg.uabi_ctx=uabiCtx;

    gmuProbeBarrier();
    int rc=gg_a750_ring_run(&ops,&cfg,res);

    for(unsigned w=0u;w<(unsigned)GG_A750_RING_WINDOWS;++w) {
        OSSafeReleaseNULL(ctx.map[w]);
        OSSafeReleaseNULL(ctx.mem[w]);
    }
    if(!res->cb0_switched || res->cb0_restored) {
        OSSafeReleaseNULL(scrMem);
        OSSafeReleaseNULL(ib1Mem);
        OSSafeReleaseNULL(fncMem);
        OSSafeReleaseNULL(rb0Mem);
        OSSafeReleaseNULL(aqeMem);
        OSSafeReleaseNULL(sqeMem);
        OSSafeReleaseNULL(tblMem);
    }

    if(rc!=GG_A750_RING_OK && (res->rolled_back || res->phase>=(uint32_t)GG_A750_RING_PH_CP_SETUP)) {
        gmuFaulted=true;
        hardwareReady=false;
    }

    IOLog("GIULIA GPU A750 IB1: map cb0=%u restored=%u tbl=%u leaf=%u ib1=0x400a0000 scr=0x400b0000 lpac=%u\n",
        (unsigned)res->cb0_switched,(unsigned)res->cb0_restored,
        (unsigned)res->table_pages,(unsigned)res->leaf_pages,
        (unsigned)res->lpac_sid_routed);
    IOLog("GIULIA GPU A750 IB1: rb0 wptr=%u rptr=%u sh=%u ib_dw=%u rb_dw=%u fence=%#x(ok=%u) f64=%#llx(ok=%u)\n",
        (unsigned)res->wptr_submitted,(unsigned)res->rptr_observed,(unsigned)res->rptr_shadow,
        (unsigned)res->ib1_dwords,(unsigned)res->ib1_ring_dwords,
        (unsigned)res->fence_val,(unsigned)res->fence_ok,
        (unsigned long long)res->ib1_fence64_val,(unsigned)res->ib1_fence64_ok);
    IOLog("GIULIA GPU A750 IB1: scratch w0=%#x w1=%#x w2=%#x ib1_ok=%u zap=%u/%u/%u secvid=%#x->%#x\n",
        (unsigned)res->ib1_w0,(unsigned)res->ib1_w1,(unsigned)res->ib1_w2,
        (unsigned)res->ib1_ok,(unsigned)res->zap_plan_valid,(unsigned)res->zap_mode,
        (unsigned)res->zap_authenticated,(unsigned)res->secvid_trust_before,
        (unsigned)res->secvid_trust_after);
    IOLog("GIULIA GPU A750 IB1: status rbbm=%#x->%#x irq=%#x cp=%#x smmu=%#x cb0=%#x far=%#llx pc=%#x\n",
        (unsigned)res->rbbm_status_before,(unsigned)res->rbbm_status_after,
        (unsigned)res->rbbm_int_0_status,(unsigned)res->cp_int_status,
        (unsigned)res->smmu_gfsr,(unsigned)res->cb0_fsr,
        (unsigned long long)res->cb0_far,(unsigned)res->cp_sqe_pc);
    IOLog("GIULIA GPU A750 IB1: result=%s phase=%s err=%d sub=%d halt=%u rb=%u fence_ok=%u ib1_ok=%u acceleration=0\n",
        rc==GG_A750_RING_OK?"ok":"fail",gg_a750_ring_phase_name(res->phase),
        res->error,res->sub_error,(unsigned)res->cp_halted,(unsigned)res->rolled_back,
        (unsigned)res->fence_ok,(unsigned)res->ib1_ok);

    IOFree(uabiCtx,sizeof(*uabiCtx));
    IOFree(res,sizeof(*res));
    return rc==GG_A750_RING_OK?0:1;
}

/* ============================================================================
 * Milestone G5B: Persistent Online Hardware RB0/CB0 Engine (`gpu.a750.online`
 * / `gpu.a750.offline`) + Live CB0 User-BO Mapping + Live RB0 UserClient Submit
 * ============================================================================ */

struct gg_a750_live_state {
    IOBufferMemoryDescriptor *tblMem;
    IOBufferMemoryDescriptor *sqeMem;
    IOBufferMemoryDescriptor *aqeMem;
    IOBufferMemoryDescriptor *rb0Mem;
    IOBufferMemoryDescriptor *fncMem;
    void *tblCpu;
    void *rb0Cpu;
    void *fncCpu;
    uint64_t tblPA;
    uint64_t rb0PA;
    uint64_t fncPA;
    uint64_t prevGpuRoot;
    struct gg_a750_ring_io_ctx ioCtx;
    struct gg_a750_ring_ops ringOps;
    struct gg_a750_live_cb0 cb0;
    struct ggu_ring_state ring;
    struct gg_a750_live_ring_bridge bridge;
    struct gg_a750_ring_result lastDiag;
    uint32_t online;
    uint32_t epoch;
    uint32_t lpacRouted;
    uint32_t zapMode;
    uint32_t zapAuth;
};

static uint32_t gA750LiveEpochSeq = 0u;

static int a750LiveReadTimestamp(void *cookie, uint64_t *ts_out)
{
    GiuliaGPU *self = static_cast<GiuliaGPU *>(cookie);
    return self ? self->uabiReadTimestamp(ts_out) : 1;
}

bool GiuliaGPU::isLiveOnline() const
{
    return hardwareReady && gmuActive && smmuActive && !gmuFaulted && !platformPoisoned &&
           liveState != NULL && liveState->online != 0u &&
           liveState->ring.ring_ready != 0u && liveState->ring.hung == 0u;
}

uint32_t GiuliaGPU::liveEpoch() const
{
    return liveState ? liveState->epoch : 0u;
}

/* Caller MUST hold liveLock. Quiesces CP, restores CB0 TTBR0, detaches LPAC,
 * drops GMU keepalive, and releases MMIO windows + DMA buffers iff cb0_restored. */
int GiuliaGPU::a750OfflineLocked(bool fromWatchdog)
{
    struct gg_a750_live_state *live = liveState;
    if(!live)
        return 0;

    uint32_t epoch = live->epoch;
    uint32_t submits = live->ring.total_submits;
    uint32_t mappedBos = live->cb0.mapped_bos;
    bool wasOnline = live->online != 0u;
    live->online = 0u;
    live->ring.ring_ready = 0u;
    hardwareReady = false;
    liveState = NULL;

    struct gg_a750_ring_result *tres = (struct gg_a750_ring_result *)IOMalloc(sizeof(*tres));
    uint32_t cpHalted = 0u, cb0Restored = 0u;
    if(wasOnline) {
        struct gg_a750_ring_config tcfg;
        memset(&tcfg, 0, sizeof(tcfg));
        tcfg.prev_gpu_root_pa = live->prevGpuRoot;
        if(tres) {
            memset(tres, 0, sizeof(*tres));
            tres->cb0_switched = 1u;
            tres->lpac_sid_routed = live->lpacRouted;
            gg_a750_ring_snapshot(&live->ringOps, tres);
            (void)gg_a750_ring_quiesce_and_restore(&live->ringOps, &tcfg, tres, 1, 1);
            cpHalted = tres->cp_halted;
            cb0Restored = tres->cb0_restored;
        }
    }
    if(tres)
        IOFree(tres, sizeof(*tres));

    for(unsigned w = 0u; w < (unsigned)GG_A750_RING_WINDOWS; ++w) {
        OSSafeReleaseNULL(live->ioCtx.map[w]);
        OSSafeReleaseNULL(live->ioCtx.mem[w]);
    }
    if(!wasOnline || cb0Restored != 0u) {
        OSSafeReleaseNULL(live->fncMem);
        OSSafeReleaseNULL(live->rb0Mem);
        OSSafeReleaseNULL(live->aqeMem);
        OSSafeReleaseNULL(live->sqeMem);
        OSSafeReleaseNULL(live->tblMem);
    }
    IOFree(live, sizeof(*live));

    IOLog("GIULIA GPU A750 OFFLINE: result=ok reason=%s epoch=%u submits=%u bos=%u halt=%u restored=%u hardware_ready=0 acceleration=0\n",
          fromWatchdog ? "watchdog" : "manual", (unsigned)epoch, (unsigned)submits,
          (unsigned)mappedBos, (unsigned)cpHalted, (unsigned)cb0Restored);
    return 0;
}

/* Explicit opt-in COM7 command `gpu.a750.online`: brings Adreno 750v2 up through
 * G3-LIVE + G4 (CP_ME_INIT + ZAP PAS 13 + 128 KiB pre-linked CB0 LPAE table +
 * live RB0) and keeps hardwareReady=true online for GiuliaGPUUserClient submits. */
int GiuliaGPU::a750OnlineCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 ONLINE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 ONLINE: rejected reason=power-or-host-not-prepared mode=%u prep=%u host=%u fw=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED),
              (unsigned)hostPrepared, (unsigned)firmwareVerified);
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 ONLINE: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }
    if(!liveLock) {
        IOLog("GIULIA GPU A750 ONLINE: rejected reason=no-live-lock\n");
        return 1;
    }

    IOLockLock(liveLock);
    if(isLiveOnline()) {
        uint32_t ep = liveState->epoch;
        uint32_t wp = liveState->ring.wptr;
        uint32_t sub = liveState->ring.total_submits;
        IOLockUnlock(liveLock);
        IOLog("GIULIA GPU A750 ONLINE: already_online=1 epoch=%u wptr=%u submits=%u hardware_ready=1\n",
              (unsigned)ep, (unsigned)wp, (unsigned)sub);
        return 0;
    }
    IOLockUnlock(liveLock);

    /* Automatically run G3-LIVE bring-up if GMU/SMMU are not yet active */
    if(!gmuActive || !smmuActive) {
        if(a750StartCommand() != 0 || !gmuActive || !smmuActive) {
            IOLog("GIULIA GPU A750 ONLINE: result=fail phase=g3-start err=1 hardware_ready=0 acceleration=0\n");
            return 1;
        }
    }

    a750RingCheckpoint(NULL, "online_enter", mode, (uint32_t)(gpuRoot & 0xffffffffu));

    struct gg_pack pack;
    if(!gg_pack_open((const void *)(uintptr_t)firmwareMap->getVirtualAddress(), GG_FIRMWARE_PACK_BYTES, &pack) ||
       pack.asset[GG_ASSET_SQE].size <= 4u || pack.asset[GG_ASSET_AQE].size <= 4u) {
        IOLog("GIULIA GPU A750 ONLINE: result=fail phase=preflight err=3 hardware_ready=0 acceleration=0\n");
        return 1;
    }

    size_t sqeAlloc = ((pack.asset[GG_ASSET_SQE].size - 4u) + 0x3fffu) & ~(size_t)0x3fffu;
    size_t aqeAlloc = ((pack.asset[GG_ASSET_AQE].size - 4u) + 0x3fffu) & ~(size_t)0x3fffu;
    if(!sqeAlloc || sqeAlloc > (size_t)GG_A750_RING_MAX_UCODE_BYTES ||
       !aqeAlloc || aqeAlloc > (size_t)GG_A750_RING_MAX_UCODE_BYTES) {
        IOLog("GIULIA GPU A750 ONLINE: result=fail phase=preflight err=3 hardware_ready=0 acceleration=0\n");
        return 1;
    }

    struct gg_a750_live_state *live = (struct gg_a750_live_state *)IOMalloc(sizeof(*live));
    struct gg_a750_ring_result *res = (struct gg_a750_ring_result *)IOMalloc(sizeof(*res));
    IOBufferMemoryDescriptor *tblMem = gpuAllocateHostMemory(GG_A750_LIVE_TABLE_BYTES, true);
    IOBufferMemoryDescriptor *sqeMem = gpuAllocateHostMemory(sqeAlloc, true);
    IOBufferMemoryDescriptor *aqeMem = gpuAllocateHostMemory(aqeAlloc, true);
    IOBufferMemoryDescriptor *rb0Mem = gpuAllocateHostMemory(GG_A750_RING_RB0_BYTES, true);
    IOBufferMemoryDescriptor *fncMem = gpuAllocateHostMemory(0x4000u, true);

    IOByteCount tblSpan = 0, sqeSpan = 0, aqeSpan = 0, rb0Span = 0, fncSpan = 0;
    uint64_t tblPA = tblMem ? tblMem->getPhysicalSegment(0, &tblSpan, kIOMemoryMapperNone) : 0;
    uint64_t sqePA = sqeMem ? sqeMem->getPhysicalSegment(0, &sqeSpan, kIOMemoryMapperNone) : 0;
    uint64_t aqePA = aqeMem ? aqeMem->getPhysicalSegment(0, &aqeSpan, kIOMemoryMapperNone) : 0;
    uint64_t rb0PA = rb0Mem ? rb0Mem->getPhysicalSegment(0, &rb0Span, kIOMemoryMapperNone) : 0;
    uint64_t fncPA = fncMem ? fncMem->getPhysicalSegment(0, &fncSpan, kIOMemoryMapperNone) : 0;
    void *tblCpu = tblMem ? tblMem->getBytesNoCopy() : NULL;
    void *sqeCpu = sqeMem ? sqeMem->getBytesNoCopy() : NULL;
    void *aqeCpu = aqeMem ? aqeMem->getBytesNoCopy() : NULL;
    void *rb0Cpu = rb0Mem ? rb0Mem->getBytesNoCopy() : NULL;
    void *fncCpu = fncMem ? fncMem->getBytesNoCopy() : NULL;

    if(!live || !res || !tblMem || !sqeMem || !aqeMem || !rb0Mem || !fncMem ||
       !gpuHostRangeValid(tblCpu, tblPA, tblSpan, GG_A750_LIVE_TABLE_BYTES) ||
       !gpuHostRangeValid(sqeCpu, sqePA, sqeSpan, sqeAlloc) ||
       !gpuHostRangeValid(aqeCpu, aqePA, aqeSpan, aqeAlloc) ||
       !gpuHostRangeValid(rb0Cpu, rb0PA, rb0Span, GG_A750_RING_RB0_BYTES) ||
       !gpuHostRangeValid(fncCpu, fncPA, fncSpan, 0x4000u)) {
        IOLog("GIULIA GPU A750 ONLINE: result=fail phase=preflight err=5 hardware_ready=0 acceleration=0\n");
        if(res) IOFree(res, sizeof(*res));
        if(live) IOFree(live, sizeof(*live));
        OSSafeReleaseNULL(fncMem);
        OSSafeReleaseNULL(rb0Mem);
        OSSafeReleaseNULL(aqeMem);
        OSSafeReleaseNULL(sqeMem);
        OSSafeReleaseNULL(tblMem);
        return 1;
    }

    if(!manualMemoryPinned) {
        manualMemoryPinned = true;
        retain();
    }

    memset(live, 0, sizeof(*live));
    live->tblMem = tblMem; live->sqeMem = sqeMem; live->aqeMem = aqeMem;
    live->rb0Mem = rb0Mem; live->fncMem = fncMem;
    live->tblCpu = tblCpu; live->rb0Cpu = rb0Cpu; live->fncCpu = fncCpu;
    live->tblPA = tblPA;   live->rb0PA = rb0PA;   live->fncPA = fncPA;
    live->prevGpuRoot = gpuRoot;

    live->ioCtx.self = this;
    live->ioCtx.zapFw = pack.asset[GG_ASSET_ZAP].data;
    live->ioCtx.zapFwBytes = pack.asset[GG_ASSET_ZAP].size;

    live->ringOps.cookie = &live->ioCtx;
    live->ringOps.read32 = a750RingRead32;
    live->ringOps.write32 = a750RingWrite32;
    live->ringOps.read64 = a750RingRead64;
    live->ringOps.write64 = a750RingWrite64;
    live->ringOps.barrier = a750Barrier;
    live->ringOps.delay_us = a750DelayUs;
    live->ringOps.cache_publish = a750CachePublish;
    live->ringOps.zap_load = a750RingZapLoad;
    live->ringOps.smmu_aperture = a750RingSmmuAperture;
    live->ringOps.checkpoint = a750RingCheckpoint;

    struct gg_a750_ring_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.prev_gpu_root_pa = gpuRoot;
    cfg.table_cpu = tblCpu;
    cfg.table_pa = tblPA;
    cfg.table_bytes = GG_A750_LIVE_TABLE_BYTES;
    cfg.sqe_cpu = sqeCpu;
    cfg.sqe_pa = sqePA;
    cfg.sqe_buf_bytes = sqeAlloc;
    cfg.aqe_cpu = aqeCpu;
    cfg.aqe_pa = aqePA;
    cfg.aqe_buf_bytes = aqeAlloc;
    cfg.rb0_cpu = rb0Cpu;
    cfg.rb0_pa = rb0PA;
    cfg.rb0_bytes = GG_A750_RING_RB0_BYTES;
    cfg.fence_cpu = fncCpu;
    cfg.fence_pa = fncPA;
    cfg.fence_bytes = 0x4000u;
    cfg.sqe_fw = pack.asset[GG_ASSET_SQE].data;
    cfg.sqe_fw_bytes = pack.asset[GG_ASSET_SQE].size;
    cfg.aqe_fw = pack.asset[GG_ASSET_AQE].data;
    cfg.aqe_fw_bytes = pack.asset[GG_ASSET_AQE].size;
    cfg.zap_fw = pack.asset[GG_ASSET_ZAP].data;
    cfg.zap_fw_bytes = pack.asset[GG_ASSET_ZAP].size;
    cfg.allow_direct_secvid_write = 0u;
    cfg.keep_online = 1u;

    gmuProbeBarrier();
    int rc = gg_a750_ring_run(&live->ringOps, &cfg, res);
    if(rc != GG_A750_RING_OK || !res->kept_online) {
        for(unsigned w = 0u; w < (unsigned)GG_A750_RING_WINDOWS; ++w) {
            OSSafeReleaseNULL(live->ioCtx.map[w]);
            OSSafeReleaseNULL(live->ioCtx.mem[w]);
        }
        if(!res->cb0_switched || res->cb0_restored) {
            OSSafeReleaseNULL(live->fncMem);
            OSSafeReleaseNULL(live->rb0Mem);
            OSSafeReleaseNULL(live->aqeMem);
            OSSafeReleaseNULL(live->sqeMem);
            OSSafeReleaseNULL(live->tblMem);
        }
        if(res->rolled_back || res->phase >= (uint32_t)GG_A750_RING_PH_CP_SETUP) {
            gmuFaulted = true;
            hardwareReady = false;
        }
        IOLog("GIULIA GPU A750 ONLINE: result=fail phase=%s err=%d sub=%d halt=%u rb=%u hardware_ready=0 acceleration=0\n",
              gg_a750_ring_phase_name(res->phase), res->error, res->sub_error,
              (unsigned)res->cp_halted, (unsigned)res->rolled_back);
        IOFree(res, sizeof(*res));
        IOFree(live, sizeof(*live));
        return 1;
    }

    int cb0Rc = gg_a750_live_cb0_init(&live->cb0, (uint64_t *)tblCpu, tblPA,
                                      GG_A750_LIVE_TABLE_BYTES, GG_A750_RING_CB0_ASID);
    volatile uint32_t *fence32Cpu = (volatile uint32_t *)fncCpu + (GG_A750_RING_OFF_FENCE / 4u);
    volatile uint64_t *fence64Cpu = (volatile uint64_t *)fncCpu + (GG_A750_RING_OFF_FENCE64 / 8u);
    int rngRc = (cb0Rc == GGU_OK) ?
                ggu_ring_init(&live->ring, (uint32_t *)rb0Cpu, GG_A750_RING_RB0_DWORDS,
                              fence32Cpu, (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE,
                              fence64Cpu, (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE64) :
                cb0Rc;
    if(rngRc != GGU_OK || !giulia_gpu_cache_publish(fncCpu, 0x4000u)) {
        struct gg_a750_ring_result tres;
        memset(&tres, 0, sizeof(tres));
        tres.cb0_switched = 1u;
        tres.lpac_sid_routed = res->lpac_sid_routed;
        (void)gg_a750_ring_quiesce_and_restore(&live->ringOps, &cfg, &tres, 1, 1);
        for(unsigned w = 0u; w < (unsigned)GG_A750_RING_WINDOWS; ++w) {
            OSSafeReleaseNULL(live->ioCtx.map[w]);
            OSSafeReleaseNULL(live->ioCtx.mem[w]);
        }
        if(tres.cb0_restored) {
            OSSafeReleaseNULL(live->fncMem);
            OSSafeReleaseNULL(live->rb0Mem);
            OSSafeReleaseNULL(live->aqeMem);
            OSSafeReleaseNULL(live->sqeMem);
            OSSafeReleaseNULL(live->tblMem);
        }
        hardwareReady = false;
        IOLog("GIULIA GPU A750 ONLINE: result=fail phase=live-init err=%d hardware_ready=0 acceleration=0\n", rngRc);
        IOFree(res, sizeof(*res));
        IOFree(live, sizeof(*live));
        return 1;
    }
    gmuProbeBarrier();

    live->ring.wptr = res->wptr_submitted;
    live->ring.rptr_cached = res->wptr_submitted;
    live->ring.next_seq64 = 1u;

    live->bridge.ring_ops = &live->ringOps;
    live->bridge.last_ao = &live->lastDiag;
    live->bridge.ts_cookie = this;
    live->bridge.read_timestamp = a750LiveReadTimestamp;

    live->lpacRouted = res->lpac_sid_routed;
    live->zapMode = res->zap_mode;
    live->zapAuth = res->zap_authenticated;

    uint32_t epoch = __atomic_add_fetch(&gA750LiveEpochSeq, 1u, __ATOMIC_RELAXED);
    if(epoch == 0u)
        epoch = __atomic_add_fetch(&gA750LiveEpochSeq, 1u, __ATOMIC_RELAXED);
    live->epoch = epoch;

    IOLockLock(liveLock);
    live->online = 1u;
    liveState = live;
    hardwareReady = true;
    IOLockUnlock(liveLock);

    IOLog("GIULIA GPU A750 ONLINE: result=ok epoch=%u wptr=%u tbl=%u va=0x40100000..0x43c00000 lpac=%u zap=%u/%u hardware_ready=1 acceleration=0\n",
          (unsigned)epoch, (unsigned)live->ring.wptr, (unsigned)res->table_pages,
          (unsigned)live->lpacRouted, (unsigned)live->zapMode, (unsigned)live->zapAuth);
    IOFree(res, sizeof(*res));
    return 0;
}

int GiuliaGPU::a750OfflineCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 OFFLINE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    giulia_screen_clear_overlay();
    if(!liveLock)
        return 1;
    IOLockLock(liveLock);
    if(!liveState || !liveState->online) {
        IOLockUnlock(liveLock);
        IOLog("GIULIA GPU A750 OFFLINE: already_offline=1 hardware_ready=0\n");
        return 0;
    }
    int rc = a750OfflineLocked(false);
    IOLockUnlock(liveLock);
    return rc;
}

/* Capture and log GX hang-state diagnostics strictly while GX is powered on,
 * AHB fence is open (0), SMMU is clean, and GMU FW has no NMI/CM3 fault. */
static void a750LogGxHangDiag(const struct gg_a750_ring_ops *ops,
                              struct gg_a750_ring_result *diag,
                              const char *tag)
{
    if(!ops || !diag)
        return;
    if(!gg_a750_ring_gx_safe(diag)) {
        IOLog("GIULIA GPU A750 HANGDIAG[%s]: skipped=gx_unsafe pwr=%#x fnc=%#x gfsr=%#x cb0=%#x cb2=%#x fw=%#x irq=%#x\n",
              tag ? tag : "?",
              (unsigned)diag->gmu_gx_pwr_clk, (unsigned)diag->gmu_ahb_fence,
              (unsigned)diag->smmu_gfsr, (unsigned)diag->cb0_fsr,
              (unsigned)diag->cb2_fsr, (unsigned)diag->gmu_fw_init,
              (unsigned)diag->gmu_irq_info);
        return;
    }

    uint32_t rbbm = 0u, rbbm3 = 0u, cpInt = 0u, hwFlt = 0u, prot = 0u;
    uint32_t st1 = 0u, sqeCntl = 0u, sqePc = 0u, ib1Lo = 0u, ib1Hi = 0u, ib1Rem = 0u;
    uint32_t roqRb = 0u, roqIb1 = 0u, roqSds = 0u, roqAvailIb1 = 0u;

    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_STATUS, &rbbm);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_STATUS3, &rbbm3);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_INTERRUPT_STATUS, &cpInt);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_HW_FAULT, &hwFlt);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_PROTECT_STATUS, &prot);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_STATUS_1, &st1);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_CNTL, &sqeCntl);
    if(gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_STAT_ADDR, 0u) == 0 &&
       (!ops->barrier || ops->barrier(ops->cookie) == 0))
        (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_STAT_DATA, &sqePc);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_IB1_BASE_LO, &ib1Lo);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_IB1_BASE_HI, &ib1Hi);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_IB1_REM_SIZE, &ib1Rem);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_ROQ_RB_STATUS, &roqRb);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_ROQ_IB1_STATUS, &roqIb1);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_ROQ_SDS_STATUS, &roqSds);
    (void)gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_ROQ_AVAIL_IB1, &roqAvailIb1);

    diag->rbbm_status_after = rbbm;
    diag->rbbm_status3 = rbbm3;
    diag->cp_int_status = cpInt;
    diag->cp_hw_fault = hwFlt;
    diag->cp_protect_status = prot;
    diag->cp_sqe_pc = sqePc;

    uint64_t ib1Base = ((uint64_t)ib1Hi << 32) | (uint64_t)ib1Lo;
    IOLog("GIULIA GPU A750 HANGDIAG[%s]: rbbm=%#x rbbm3=%#x cp_int=%#x hw_flt=%#x prot=%#x st1=%#x sqe_cntl=%#x sqe_pc=%#x ib1=0x%llx rem=%#x\n",
          tag ? tag : "?",
          (unsigned)rbbm, (unsigned)rbbm3, (unsigned)cpInt, (unsigned)hwFlt,
          (unsigned)prot, (unsigned)st1, (unsigned)sqeCntl, (unsigned)sqePc,
          (unsigned long long)ib1Base, (unsigned)ib1Rem);
    IOLog("GIULIA GPU A750 HANGDIAG[%s]: roq rb=%#x ib1=%#x sds=%#x avail_ib1=%#x\n",
          tag ? tag : "?",
          (unsigned)roqRb, (unsigned)roqIb1, (unsigned)roqSds, (unsigned)roqAvailIb1);
}

/* Bounded periodic AO-only watchdog tick (ZERO GX reads; ZERO MMIO when offline). */
void GiuliaGPU::a750WatchdogTick()
{
    if(!liveLock || !liveState || !liveState->online)
        return;
    bool faulted = false;
    IOLockLock(liveLock);
    if(liveState && liveState->online) {
        if(gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag) != 0) {
            liveState->ring.hung = 1u;
            liveState->ring.hang_count++;
            gmuFaulted = true;
            hardwareReady = false;
            faulted = true;
            IOLog("GIULIA GPU A750 WATCHDOG: fault gfsr=%#x cb0=%#x far=%#llx pwr=%#x fnc=%#x irq=%#x fw=%#x\n",
                  (unsigned)liveState->lastDiag.smmu_gfsr, (unsigned)liveState->lastDiag.cb0_fsr,
                  (unsigned long long)liveState->lastDiag.cb0_far,
                  (unsigned)liveState->lastDiag.gmu_gx_pwr_clk, (unsigned)liveState->lastDiag.gmu_ahb_fence,
                  (unsigned)liveState->lastDiag.rbbm_int_0_status, (unsigned)liveState->lastDiag.gmu_fw_init);
            a750LogGxHangDiag(&liveState->ringOps, &liveState->lastDiag, "watchdog");
            (void)a750OfflineLocked(true);
        }
    }
    IOLockUnlock(liveLock);
    if(faulted)
        giulia_screen_clear_overlay();
}

int GiuliaGPU::liveMapBo(IOBufferMemoryDescriptor *mem, uint64_t aligned_size, uint64_t iova,
                         uint32_t flags, uint32_t *epoch_out)
{
    if(epoch_out)
        *epoch_out = 0u;
    if(!mem || !liveLock || aligned_size == 0u || (aligned_size & 4095u) != 0u)
        return GGU_ERR_INVAL;

    IOLockLock(liveLock);
    if(!isLiveOnline()) {
        IOLockUnlock(liveLock);
        return GGU_ERR_NOT_READY;
    }

    IOByteCount firstSpan = 0;
    uint64_t firstPA = mem->getPhysicalSegment(0, &firstSpan, kIOMemoryMapperNone);
    int rc;
    if(firstSpan >= aligned_size) {
        rc = gg_a750_live_cb0_map_contig(&liveState->ringOps, &liveState->cb0,
                                         iova, firstPA, aligned_size, flags);
    } else {
        uint32_t pages = (uint32_t)(aligned_size >> 12);
        uint64_t *pas = (uint64_t *)IOMalloc((size_t)pages * sizeof(uint64_t));
        if(!pas) {
            IOLockUnlock(liveLock);
            return GGU_ERR_NOMEM;
        }
        bool ok = true;
        for(uint32_t p = 0u; p < pages; ++p) {
            IOByteCount segSpan = 0;
            uint64_t pa = mem->getPhysicalSegment((IOByteCount)p * 4096u, &segSpan, kIOMemoryMapperNone);
            if(segSpan < 4096u || !gg_a750_pa_valid(pa)) {
                ok = false;
                break;
            }
            pas[p] = pa;
        }
        rc = ok ? gg_a750_live_cb0_map_pages(&liveState->ringOps, &liveState->cb0,
                                             iova, pas, pages, flags) : GGU_ERR_NOMEM;
        IOFree(pas, (size_t)pages * sizeof(uint64_t));
    }

    if(rc == GGU_OK && epoch_out)
        *epoch_out = liveState->epoch;
    IOLockUnlock(liveLock);
    return rc;
}

void GiuliaGPU::liveUnmapBo(uint64_t iova, uint64_t aligned_size, uint32_t mapped_epoch)
{
    if(!liveLock || mapped_epoch == 0u || aligned_size == 0u)
        return;
    IOLockLock(liveLock);
    if(liveState && liveState->online && liveState->epoch == mapped_epoch)
        (void)gg_a750_live_cb0_unmap(&liveState->ringOps, &liveState->cb0, iova, aligned_size);
    IOLockUnlock(liveLock);
}

int GiuliaGPU::liveDispatchRing(struct ggu_context *ctx, uint32_t selector,
                                const void *in_buf, size_t in_len,
                                void *out_buf, size_t out_cap, size_t *out_used)
{
    if(!out_used)
        return GGU_ERR_INVAL;
    *out_used = 0u;
    if(!liveLock)
        return GGU_ERR_NOT_READY;

    struct ggu_device_info dev;
    ggu_device_info_init_a750v2(&dev);
    dev.va_start = GG_A750_LIVE_VA_START;
    dev.va_size = GG_A750_LIVE_VA_SIZE;

    if(selector == GGU_SEL_WAIT_FENCE && in_buf && in_len == sizeof(struct ggu_wait_fence_req) &&
       out_buf && out_cap == sizeof(struct ggu_wait_fence_rsp)) {
        struct ggu_wait_fence_req req;
        struct ggu_wait_fence_rsp rsp;
        memcpy(&req, in_buf, sizeof(req));
        memset(&rsp, 0, sizeof(rsp));

        uint64_t remainingNs = req.timeout_ns;
        uint32_t totalElapsedUs = 0u;
        const uint64_t sliceNs = UINT64_C(50000000); /* 50ms lock slice so offline is never starved */
        int rc = GGU_ERR_TIMEOUT;

        for(;;) {
            struct ggu_wait_fence_req sreq = req;
            struct ggu_wait_fence_rsp srsp;
            memset(&srsp, 0, sizeof(srsp));
            if((req.flags & GGU_WAIT_FLAG_NONBLOCK) == 0u && remainingNs > sliceNs)
                sreq.timeout_ns = sliceNs;
            else
                sreq.timeout_ns = remainingNs;

            IOLockLock(liveLock);
            if(!isLiveOnline()) {
                IOLockUnlock(liveLock);
                return GGU_ERR_NOT_READY;
            }
            struct ggu_ring_ops rops;
            gg_a750_live_fill_ring_ops(&rops, &liveState->bridge);
            size_t sliceUsed = 0u;
            rc = ggu_uc_dispatch(&dev, &liveState->ring, &rops, ctx, NULL, NULL,
                                 selector, &sreq, sizeof(sreq), &srsp, sizeof(srsp), &sliceUsed);
            if(rc == GGU_ERR_FAULT) {
                gmuFaulted = true;
                hardwareReady = false;
            }
            IOLockUnlock(liveLock);

            totalElapsedUs += srsp.elapsed_us;
            rsp = srsp;
            rsp.elapsed_us = totalElapsedUs;

            if(rc != GGU_ERR_TIMEOUT || (req.flags & GGU_WAIT_FLAG_NONBLOCK) != 0u ||
               remainingNs <= sliceNs)
                break;
            remainingNs -= sliceNs;
        }

        if(rc == GGU_OK)
            gmuProbeBarrier();
        if(rc == GGU_OK || rc == GGU_ERR_TIMEOUT || rc == GGU_ERR_FAULT) {
            memcpy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
        }
        return rc;
    }

    IOLockLock(liveLock);
    if(!isLiveOnline()) {
        IOLockUnlock(liveLock);
        return GGU_ERR_NOT_READY;
    }
    struct ggu_ring_ops rops;
    gg_a750_live_fill_ring_ops(&rops, &liveState->bridge);
    int rc = ggu_uc_dispatch(&dev, &liveState->ring, &rops, ctx, NULL, NULL,
                             selector, in_buf, in_len, out_buf, out_cap, out_used);
    if(rc == GGU_ERR_FAULT) {
        gmuFaulted = true;
        hardwareReady = false;
    }
    IOLockUnlock(liveLock);
    return rc;
}

/* ============================================================================
 * Milestone G5C: Kernel UABI Live Smoke (`gpu.a750.uabi_smoke`) &
 * Adreno 750v2 Hardware 2D Blit Fill + Copy Proof (`gpu.a750.blit`).
 * Both exercise the exact G5B persistent GEM BO + CB0 3-level LPAE + TLBIASID
 * + live RB0 submission + hardware fence wait path used by GiuliaGPUUserClient.
 * ============================================================================ */

struct gg_a750_kbo_slot {
    IOBufferMemoryDescriptor *mem;
    uint64_t iova;
    uint64_t size;
    uint32_t mappedEpoch;
};

#define GG_A750_KBO_SLOTS 8u

struct gg_a750_kbo_table {
    GiuliaGPU *gpu;
    struct gg_a750_kbo_slot slots[GG_A750_KBO_SLOTS];
};

static int a750KboAlloc(void *cookie, uint64_t aligned_size, uint64_t iova,
                        uint32_t flags, uint64_t *backing_id_out)
{
    struct gg_a750_kbo_table *tbl = static_cast<struct gg_a750_kbo_table *>(cookie);
    if(!tbl || !tbl->gpu || !backing_id_out || aligned_size == 0u || aligned_size > 0x100000u)
        return GGU_ERR_INVAL;
    uint32_t slot = GG_A750_KBO_SLOTS;
    for(uint32_t i = 0u; i < GG_A750_KBO_SLOTS; ++i) {
        if(!tbl->slots[i].mem) { slot = i; break; }
    }
    if(slot >= GG_A750_KBO_SLOTS)
        return GGU_ERR_NOSPC;

    IOBufferMemoryDescriptor *mem = gpuAllocateHostMemory((size_t)aligned_size, (flags & GGU_BO_CACHED) == 0u);
    if(!mem)
        return GGU_ERR_NOMEM;
    IOByteCount span = 0;
    uint64_t pa = mem->getPhysicalSegment(0, &span, kIOMemoryMapperNone);
    void *cpu = mem->getBytesNoCopy();
    if(!gpuHostRangeValid(cpu, pa, span, (size_t)aligned_size)) {
        OSSafeReleaseNULL(mem);
        return GGU_ERR_NOMEM;
    }
    memset(cpu, 0, (size_t)aligned_size);
    if(!giulia_gpu_cache_publish(cpu, (size_t)aligned_size)) {
        OSSafeReleaseNULL(mem);
        return GGU_ERR_IO;
    }
    uint32_t ep = 0u;
    int mrc = tbl->gpu->liveMapBo(mem, aligned_size, iova, flags, &ep);
    if(mrc != GGU_OK) {
        OSSafeReleaseNULL(mem);
        return mrc;
    }
    tbl->slots[slot].mem = mem;
    tbl->slots[slot].iova = iova;
    tbl->slots[slot].size = aligned_size;
    tbl->slots[slot].mappedEpoch = ep;
    *backing_id_out = (uint64_t)(slot + 1u);
    return GGU_OK;
}

static void a750KboFree(void *cookie, uint64_t backing_id, uint64_t iova, uint64_t aligned_size)
{
    struct gg_a750_kbo_table *tbl = static_cast<struct gg_a750_kbo_table *>(cookie);
    (void)iova;
    (void)aligned_size;
    if(!tbl || !tbl->gpu || backing_id < 1u || backing_id > GG_A750_KBO_SLOTS)
        return;
    uint32_t slot = (uint32_t)(backing_id - 1u);
    if(tbl->slots[slot].mappedEpoch != 0u)
        tbl->gpu->liveUnmapBo(tbl->slots[slot].iova, tbl->slots[slot].size,
                              tbl->slots[slot].mappedEpoch);
    OSSafeReleaseNULL(tbl->slots[slot].mem);
    memset(&tbl->slots[slot], 0, sizeof(tbl->slots[slot]));
}

static IOBufferMemoryDescriptor *a750KboGetMem(struct gg_a750_kbo_table *tbl,
                                              const struct ggu_context *ctx,
                                              uint32_t handle)
{
    const struct ggu_bo *bo = ggu_ctx_find_bo_const(ctx, handle);
    if(!bo || bo->backing_id < 1u || bo->backing_id > GG_A750_KBO_SLOTS)
        return NULL;
    return tbl->slots[(uint32_t)(bo->backing_id - 1u)].mem;
}

static int a750LiveSubmitAndWait(GiuliaGPU *self, struct ggu_context *ctx,
                                 uint32_t ib_handle, uint64_t ib_iova, uint32_t ib_dwords,
                                 struct ggu_submit_ib_rsp *srsp_out,
                                 struct ggu_wait_fence_rsp *wrsp_out)
{
    struct ggu_submit_ib_req sreq;
    struct ggu_wait_fence_req wreq;
    size_t used = 0u;

    memset(&sreq, 0, sizeof(sreq));
    memset(srsp_out, 0, sizeof(*srsp_out));
    memset(wrsp_out, 0, sizeof(*wrsp_out));

    sreq.nr_ibs = 1u;
    sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
    sreq.ibs[0].iova = ib_iova;
    sreq.ibs[0].bo_handle = ib_handle;
    sreq.ibs[0].dwords = ib_dwords;
    sreq.ibs[0].offset_bytes = 0u;
    sreq.ibs[0].flags = 0u;

    int rc = self->liveDispatchRing(ctx, GGU_SEL_SUBMIT_IB,
                                    &sreq, sizeof(sreq), srsp_out, sizeof(*srsp_out), &used);
    if(rc != GGU_OK || used != sizeof(*srsp_out))
        return rc != GGU_OK ? rc : GGU_ERR_IO;

    memset(&wreq, 0, sizeof(wreq));
    wreq.fence_seq64 = srsp_out->fence_seq64;
    wreq.fence_seq32 = srsp_out->fence_seq32;
    wreq.timeout_ns = UINT64_C(2000000000); /* 2s bounded wait */
    wreq.flags = 0u;

    used = 0u;
    rc = self->liveDispatchRing(ctx, GGU_SEL_WAIT_FENCE,
                                &wreq, sizeof(wreq), wrsp_out, sizeof(*wrsp_out), &used);
    if(rc != GGU_OK || used != sizeof(*wrsp_out) || !wrsp_out->signaled || wrsp_out->hung)
        return rc != GGU_OK ? rc : GGU_ERR_TIMEOUT;

    return GGU_OK;
}

/* Explicit opt-in COM7 command `gpu.a750.uabi_smoke`: exercises the exact G5B
 * persistent GEM BO + CB0 3-level LPAE map/unmap + TLBIASID + live RB0 submit
 * + hardware fence wait path on real silicon (`0xCAFEBABE` / `0x1337C0DE`). */
int GiuliaGPU::a750UabiSmokeCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 UABI_SMOKE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 UABI_SMOKE: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 UABI_SMOKE: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 UABI_SMOKE: result=fail err=-8 smoke_ok=0 kept_online=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t smokeOk = 0u, w0 = 0u, w1 = 0u, tlbAfter = 0u;
    struct ggu_gem_new_rsp ibBo, resBo;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_rsp wrsp;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&resBo, 0, sizeof(resBo));
    memset(&srsp, 0, sizeof(srsp));
    memset(&wrsp, 0, sizeof(wrsp));

    if(ctx) {
        rc = ggu_ctx_init(ctx, 0x5100u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GGU_PAGE_SIZE;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &resBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *resMem = a750KboGetMem(&kbo, ctx, resBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            volatile uint32_t *resWords = resMem ? (volatile uint32_t *)resMem->getBytesNoCopy() : NULL;
            uint32_t pos = 0u;
            if(!ibWords || !resWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                resWords[0] = GG_A750_UABI_SMOKE_SENTINEL0;
                resWords[1] = GG_A750_UABI_SMOKE_SENTINEL1;
                rc = gg_a750_blit_build_uabi_smoke(ibWords, 64u, &pos, resBo.iova,
                                                   GG_A750_UABI_SMOKE_MAGIC0, GG_A750_UABI_SMOKE_MAGIC1);
                if(rc == GGU_OK &&
                   (!giulia_gpu_cache_publish((const void *)resWords, GGU_PAGE_SIZE) ||
                    !giulia_gpu_cache_publish(ibWords, GGU_PAGE_SIZE))) {
                    rc = GGU_ERR_IO;
                }
                if(rc == GGU_OK) {
                    gmuProbeBarrier();
                    rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos, &srsp, &wrsp);
                }
                if(rc == GGU_OK) {
                    gmuProbeBarrier();
                    w0 = resWords[0];
                    w1 = resWords[1];
                    smokeOk = (w0 == GG_A750_UABI_SMOKE_MAGIC0 &&
                               w1 == GG_A750_UABI_SMOKE_MAGIC1) ? 1u : 0u;
                    if(!smokeOk)
                        rc = GGU_ERR_FAULT;
                }
            }
        }
        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
        IOFree(ctx, sizeof(*ctx));
    }

    if(liveLock) {
        IOLockLock(liveLock);
        if(liveState)
            tlbAfter = liveState->cb0.tlb_flushes;
        IOLockUnlock(liveLock);
    }

    if(!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 UABI_SMOKE: bo ib=0x%llx res=0x%llx fence=%llu wptr=%u elapsed=%uus w0=%#x w1=%#x tlb=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)resBo.iova,
          (unsigned long long)srsp.fence_seq64, (unsigned)srsp.wptr_after,
          (unsigned)wrsp.elapsed_us, (unsigned)w0, (unsigned)w1, (unsigned)tlbAfter);
    IOLog("GIULIA GPU A750 UABI_SMOKE: result=%s err=%d smoke_ok=%u kept_online=%u acceleration=0\n",
          (rc == GGU_OK && smokeOk) ? "ok" : "fail", rc, (unsigned)smokeOk,
          (unsigned)(wasOnline && isLiveOnline()));
    return (rc == GGU_OK && smokeOk) ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.blit`: Milestone G5C hardware 2D blit
 * proof (Pass A: RB_A2D solid fill 0xFF336699 into 64x64 dst_bo + CCU/UCHE flush;
 * Pass B: TPL1/SP/RB_A2D 64x64 linear copy src_bo -> dst_bo + CCU/UCHE flush). */
int GiuliaGPU::a750BlitCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 BLIT: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 BLIT: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 BLIT: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 BLIT: result=fail err=-8 fill_ok=0 copy_ok=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t fillOk = 0u, fillMis = GG_A750_BLIT_PIXELS, fillP0 = 0u, fillPN = 0u, fillCrc = 0u;
    uint32_t copyOk = 0u, copyMis = GG_A750_BLIT_PIXELS, copyP0 = 0u, copyPN = 0u, srcCrc = 0u, dstCrc = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u, tlbAfter = 0u;
    uint64_t cb0Far = 0u;
    struct ggu_gem_new_rsp ibBo, srcBo, dstBo;
    struct ggu_submit_ib_rsp fillSub, copySub;
    struct ggu_wait_fence_rsp fillWait, copyWait;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&srcBo, 0, sizeof(srcBo));
    memset(&dstBo, 0, sizeof(dstBo));
    memset(&fillSub, 0, sizeof(fillSub));
    memset(&copySub, 0, sizeof(copySub));
    memset(&fillWait, 0, sizeof(fillWait));
    memset(&copyWait, 0, sizeof(copyWait));

    if(ctx) {
        rc = ggu_ctx_init(ctx, 0x5200u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GG_A750_BLIT_SURFACE_BYTES;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &srcBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &dstBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *srcMem = a750KboGetMem(&kbo, ctx, srcBo.handle);
            IOBufferMemoryDescriptor *dstMem = a750KboGetMem(&kbo, ctx, dstBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            uint32_t *srcWords = srcMem ? (uint32_t *)srcMem->getBytesNoCopy() : NULL;
            volatile uint32_t *dstWords = dstMem ? (volatile uint32_t *)dstMem->getBytesNoCopy() : NULL;
            if(!ibWords || !srcWords || !dstWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                /* Populate non-trivial 64x64 RGBA8888 source pattern & poison dst with sentinel */
                for(uint32_t y = 0u; y < GG_A750_BLIT_HEIGHT; ++y) {
                    for(uint32_t x = 0u; x < GG_A750_BLIT_WIDTH; ++x) {
                        uint32_t idx = y * GG_A750_BLIT_WIDTH + x;
                        srcWords[idx] = gg_a750_blit_pattern_pixel(x, y);
                        dstWords[idx] = GG_A750_BLIT_SENTINEL;
                    }
                }
                if(!giulia_gpu_cache_publish(srcWords, GG_A750_BLIT_SURFACE_BYTES) ||
                   !giulia_gpu_cache_publish((const void *)dstWords, GG_A750_BLIT_SURFACE_BYTES)) {
                    rc = GGU_ERR_IO;
                }

                /* Pass A: Hardware 2D Solid Fill (0xFF336699) into 64x64 dst_bo */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_blit_build_solid_fill(ibWords, 512u, &pos, dstBo.iova,
                                                       GG_A750_BLIT_WIDTH, GG_A750_BLIT_HEIGHT,
                                                       GG_A750_BLIT_PITCH_BYTES,
                                                       GG_A750_BLIT_FILL_COLOR, 1);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_BLIT_SURFACE_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "blit_fill_submit", pos, (uint32_t)dstBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &fillSub, &fillWait);
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        fillP0 = dstWords[0];
                        fillPN = dstWords[GG_A750_BLIT_PIXELS - 1u];
                        fillOk = (uint32_t)gg_a750_blit_verify_fill(
                            dstWords, GG_A750_BLIT_PIXELS, GG_A750_BLIT_FILL_COLOR,
                            &fillMis, NULL, NULL, &fillCrc);
                        a750RingCheckpoint(NULL, "blit_fill_done", fillOk, fillP0);
                    }
                }

                /* Pass B: Hardware 2D Surface Copy (64x64 src_bo -> dst_bo) */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_blit_build_copy(ibWords, 512u, &pos, srcBo.iova, dstBo.iova,
                                                 GG_A750_BLIT_WIDTH, GG_A750_BLIT_HEIGHT,
                                                 GG_A750_BLIT_PITCH_BYTES, 0);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_BLIT_SURFACE_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "blit_copy_submit", pos, (uint32_t)srcBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &copySub, &copyWait);
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        copyP0 = dstWords[0];
                        copyPN = dstWords[GG_A750_BLIT_PIXELS - 1u];
                        copyOk = (uint32_t)gg_a750_blit_verify_copy(
                            srcWords, dstWords, GG_A750_BLIT_PIXELS,
                            &copyMis, NULL, NULL, &srcCrc, &dstCrc);
                        a750RingCheckpoint(NULL, "blit_copy_done", copyOk, copyMis);
                    }
                }

                if(rc == GGU_OK && (!fillOk || !copyOk))
                    rc = GGU_ERR_FAULT;
            }
        }

        if(liveLock) {
            IOLockLock(liveLock);
            if(liveState && liveState->online) {
                (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
                smmuGfsr = liveState->lastDiag.smmu_gfsr;
                cb0Fsr = liveState->lastDiag.cb0_fsr;
                cb0Far = liveState->lastDiag.cb0_far;
                rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
                tlbAfter = liveState->cb0.tlb_flushes;
            }
            IOLockUnlock(liveLock);
        }

        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
        IOFree(ctx, sizeof(*ctx));
    }

    if(!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 BLIT: bo ib=0x%llx src=0x%llx dst=0x%llx tlb=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)srcBo.iova,
          (unsigned long long)dstBo.iova, (unsigned)tlbAfter);
    IOLog("GIULIA GPU A750 BLIT: fill ok=%u mis=%u p0=%#x pN=%#x crc=%#x fence=%llu elapsed=%uus\n",
          (unsigned)fillOk, (unsigned)fillMis, (unsigned)fillP0, (unsigned)fillPN,
          (unsigned)fillCrc, (unsigned long long)fillSub.fence_seq64, (unsigned)fillWait.elapsed_us);
    IOLog("GIULIA GPU A750 BLIT: copy ok=%u mis=%u p0=%#x pN=%#x scrc=%#x dcrc=%#x fence=%llu elapsed=%uus\n",
          (unsigned)copyOk, (unsigned)copyMis, (unsigned)copyP0, (unsigned)copyPN,
          (unsigned)srcCrc, (unsigned)dstCrc,
          (unsigned long long)copySub.fence_seq64, (unsigned)copyWait.elapsed_us);
    IOLog("GIULIA GPU A750 BLIT: status smmu=%#x cb0=%#x far=%#llx irq=%#x kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 BLIT: result=%s err=%d fill_ok=%u copy_ok=%u acceleration=0\n",
          (rc == GGU_OK && fillOk && copyOk) ? "ok" : "fail", rc,
          (unsigned)fillOk, (unsigned)copyOk);
    return (rc == GGU_OK && fillOk && copyOk) ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.compute`: Milestone G6 programmable
 * Adreno 750v2 Shader Processor (SP) compute kernel proof:
 *   Pass A ("core"):  1x1x1 WG x 64 threads, r0.x local_id, ldg.u32 + mul.u24
 *                     + add.u + xor.b + stg.u32, immediate 64b bases.
 *   Pass B ("const"): 4x1x1 WGs x 64 threads = 256 fibers, immutable shader +
 *                     CP_LOAD_STATE6_FRAG (ST6_CONSTANTS) + WGIDCONSTID r48.x. */
int GiuliaGPU::a750ComputeCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 COMPUTE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 COMPUTE: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 COMPUTE: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 COMPUTE: result=fail err=-8 core_ok=0 const_ok=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t coreOk = 0u, coreMis = GG_A750_CS_CORE_WORDS, coreW0 = 0u, coreWN = 0u, coreCrc = 0u;
    uint32_t constOk = 0u, constMis = GG_A750_CS_CONST_WORDS, constW0 = 0u, constWN = 0u, constCrc = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u, tlbAfter = 0u;
    uint64_t cb0Far = 0u;
    struct ggu_gem_new_rsp ibBo, shBo, srcBo, dstBo;
    struct ggu_submit_ib_rsp coreSub, constSub;
    struct ggu_wait_fence_rsp coreWait, constWait;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&shBo, 0, sizeof(shBo));
    memset(&srcBo, 0, sizeof(srcBo));
    memset(&dstBo, 0, sizeof(dstBo));
    memset(&coreSub, 0, sizeof(coreSub));
    memset(&constSub, 0, sizeof(constSub));
    memset(&coreWait, 0, sizeof(coreWait));
    memset(&constWait, 0, sizeof(constWait));

    if(ctx) {
        rc = ggu_ctx_init(ctx, 0x5300u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GG_A750_CS_BO_BYTES;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &shBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &srcBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &dstBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *shMem = a750KboGetMem(&kbo, ctx, shBo.handle);
            IOBufferMemoryDescriptor *srcMem = a750KboGetMem(&kbo, ctx, srcBo.handle);
            IOBufferMemoryDescriptor *dstMem = a750KboGetMem(&kbo, ctx, dstBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            uint32_t *shWords = shMem ? (uint32_t *)shMem->getBytesNoCopy() : NULL;
            uint32_t *srcWords = srcMem ? (uint32_t *)srcMem->getBytesNoCopy() : NULL;
            volatile uint32_t *dstWords = dstMem ? (volatile uint32_t *)dstMem->getBytesNoCopy() : NULL;
            if(!ibWords || !shWords || !srcWords || !dstWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                /* Populate both A750 ir3 shader binaries into shader_bo (0x000 & 0x1000) */
                rc = gg_a750_compute_build_core_shader(
                    shWords, GG_A750_CS_SHADER_DWORDS,
                    srcBo.iova, dstBo.iova,
                    GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY);
                if(rc == GGU_OK)
                    rc = gg_a750_compute_build_const_shader(
                        shWords + (GG_A750_CS_SHADER_B_OFFSET / 4u),
                        GG_A750_CS_SHADER_DWORDS);
                if(rc == GGU_OK && !giulia_gpu_cache_publish(shWords, GG_A750_CS_BO_BYTES))
                    rc = GGU_ERR_IO;

                /* Pass A ("core"): 1x1x1 WG x 64 threads, ldg + ALU + stg */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    for(uint32_t i = 0u; i < GG_A750_CS_CORE_WORDS; ++i) {
                        srcWords[i] = gg_a750_compute_core_input(i);
                        dstWords[i] = GG_A750_CS_SENTINEL_CORE;
                    }
                    rc = gg_a750_compute_build_core_ib1(ibWords, 512u, &pos, shBo.iova, 1);
                    if(rc == GGU_OK &&
                       (!giulia_gpu_cache_publish(srcWords, GG_A750_CS_BO_BYTES) ||
                        !giulia_gpu_cache_publish((const void *)dstWords, GG_A750_CS_BO_BYTES) ||
                        !giulia_gpu_cache_publish(ibWords, GG_A750_CS_BO_BYTES))) {
                        rc = GGU_ERR_IO;
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "cs_core_submit", pos, (uint32_t)shBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &coreSub, &coreWait);
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        coreW0 = dstWords[0];
                        coreWN = dstWords[GG_A750_CS_CORE_WORDS - 1u];
                        coreOk = (uint32_t)gg_a750_compute_verify_core_vol(
                            dstWords, GG_A750_CS_CORE_WORDS,
                            GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                            &coreMis, NULL, NULL, &coreCrc);
                        a750RingCheckpoint(NULL, "cs_core_done", coreOk, coreW0);
                    }
                }

                /* Pass B ("const"): 4x1x1 WGs x 64 threads = 256 fibers, ST6_CONSTANTS + WGID */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    for(uint32_t i = 0u; i < GG_A750_CS_CONST_WORDS; ++i) {
                        srcWords[i] = gg_a750_compute_const_input(i);
                        dstWords[i] = GG_A750_CS_SENTINEL_CONST;
                    }
                    rc = gg_a750_compute_build_const_ib1(
                        ibWords, 512u, &pos,
                        shBo.iova + GG_A750_CS_SHADER_B_OFFSET,
                        srcBo.iova, dstBo.iova,
                        GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY, GG_A750_CS_ADD_BIAS, 0);
                    if(rc == GGU_OK &&
                       (!giulia_gpu_cache_publish(srcWords, GG_A750_CS_BO_BYTES) ||
                        !giulia_gpu_cache_publish((const void *)dstWords, GG_A750_CS_BO_BYTES) ||
                        !giulia_gpu_cache_publish(ibWords, GG_A750_CS_BO_BYTES))) {
                        rc = GGU_ERR_IO;
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "cs_const_submit", pos,
                                           (uint32_t)(shBo.iova + GG_A750_CS_SHADER_B_OFFSET));
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &constSub, &constWait);
                    }
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        constW0 = dstWords[0];
                        constWN = dstWords[GG_A750_CS_CONST_WORDS - 1u];
                        constOk = (uint32_t)gg_a750_compute_verify_const_vol(
                            dstWords, GG_A750_CS_CONST_WORDS,
                            GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY, GG_A750_CS_ADD_BIAS,
                            &constMis, NULL, NULL, &constCrc);
                        a750RingCheckpoint(NULL, "cs_const_done", constOk, constMis);
                    }
                }

                if(rc == GGU_OK && (!coreOk || !constOk))
                    rc = GGU_ERR_FAULT;
            }
        }

        if(liveLock) {
            IOLockLock(liveLock);
            if(liveState && liveState->online) {
                (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
                smmuGfsr = liveState->lastDiag.smmu_gfsr;
                cb0Fsr = liveState->lastDiag.cb0_fsr;
                cb0Far = liveState->lastDiag.cb0_far;
                rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
                tlbAfter = liveState->cb0.tlb_flushes;
            }
            IOLockUnlock(liveLock);
        }

        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
        IOFree(ctx, sizeof(*ctx));
    }

    if(!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 COMPUTE: bo ib=0x%llx sh=0x%llx src=0x%llx dst=0x%llx tlb=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)shBo.iova,
          (unsigned long long)srcBo.iova, (unsigned long long)dstBo.iova, (unsigned)tlbAfter);
    IOLog("GIULIA GPU A750 COMPUTE: core ok=%u mis=%u w0=%#x wN=%#x crc=%#x fence=%llu elapsed=%uus\n",
          (unsigned)coreOk, (unsigned)coreMis, (unsigned)coreW0, (unsigned)coreWN,
          (unsigned)coreCrc, (unsigned long long)coreSub.fence_seq64, (unsigned)coreWait.elapsed_us);
    IOLog("GIULIA GPU A750 COMPUTE: const ok=%u mis=%u w0=%#x wN=%#x crc=%#x fence=%llu elapsed=%uus\n",
          (unsigned)constOk, (unsigned)constMis, (unsigned)constW0, (unsigned)constWN,
          (unsigned)constCrc, (unsigned long long)constSub.fence_seq64, (unsigned)constWait.elapsed_us);
    IOLog("GIULIA GPU A750 COMPUTE: status smmu=%#x cb0=%#x far=%#llx irq=%#x kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 COMPUTE: result=%s err=%d core_ok=%u const_ok=%u acceleration=0\n",
          (rc == GGU_OK && coreOk && constOk) ? "ok" : "fail", rc,
          (unsigned)coreOk, (unsigned)constOk);
    return (rc == GGU_OK && coreOk && constOk) ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.draw3d`: Milestone G7 hardware 3D
 * graphics direct-render pipeline proof on Adreno 750v2 (0x43051401):
 *   Pass A ("flat"): 64x64 2D clear (0xff101820) + VFD/SP_VS/VPC/GRAS/SP_FS/
 *                    RB_MRT0 flat 3D triangle (0xff33aa55, 1128 lit px).
 *   Pass B ("grad"): 64x64 2D clear (0xff101820) + smooth Gouraud RGB 3D
 *                    triangle via VPC varying + bary.f (ei) + RB_MRT0. */
int GiuliaGPU::a750Draw3dCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 DRAW3D: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 DRAW3D: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 DRAW3D: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 DRAW3D: result=fail err=-8 flat_ok=0 grad_ok=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t flatOk = 0u, flatVerified = 0u, flatLit = 0u, flatInMis = 0u, flatBgMis = 0u;
    uint32_t flatBg = 0u, flatCen = 0u, flatCrc = 0u;
    uint32_t bcLast = 0u, bcVal = 0u, bcMask = 0u;
    uint32_t gradOk = 0u, gradVerified = 0u, gradLit = 0u, gradMis = 0u, gradBgMis = 0u;
    uint32_t gradBg = 0u, gradCen = 0u, gradRV = 0u, gradGV = 0u, gradBV = 0u, gradCrc = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u, tlbAfter = 0u;
    uint64_t cb0Far = 0u;
    struct ggu_gem_new_rsp ibBo, shBo, vbBo, rtBo;
    struct ggu_submit_ib_rsp flatSub, gradSub;
    struct ggu_wait_fence_rsp flatWait, gradWait;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&shBo, 0, sizeof(shBo));
    memset(&vbBo, 0, sizeof(vbBo));
    memset(&rtBo, 0, sizeof(rtBo));
    memset(&flatSub, 0, sizeof(flatSub));
    memset(&gradSub, 0, sizeof(gradSub));
    memset(&flatWait, 0, sizeof(flatWait));
    memset(&gradWait, 0, sizeof(gradWait));

    if(ctx) {
        rc = ggu_ctx_init(ctx, 0x5400u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GG_A750_D3D_BO_BYTES;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &shBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &vbBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &rtBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *shMem = a750KboGetMem(&kbo, ctx, shBo.handle);
            IOBufferMemoryDescriptor *vbMem = a750KboGetMem(&kbo, ctx, vbBo.handle);
            IOBufferMemoryDescriptor *rtMem = a750KboGetMem(&kbo, ctx, rtBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            uint32_t *shWords = shMem ? (uint32_t *)shMem->getBytesNoCopy() : NULL;
            uint32_t *vbWords = vbMem ? (uint32_t *)vbMem->getBytesNoCopy() : NULL;
            volatile uint32_t *rtWords = rtMem ? (volatile uint32_t *)rtMem->getBytesNoCopy() : NULL;
            if(!ibWords || !shWords || !vbWords || !rtWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                /* Populate all 4 A750 3D ir3 shaders (VS/FS flat & grad) + 3-vertex RGB VB */
                rc = gg_a750_draw3d_build_vs_flat(shWords + (GG_A750_D3D_OFF_VS_FLAT / 4u),
                                                  GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_fs_flat(shWords + (GG_A750_D3D_OFF_FS_FLAT / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_vs_grad(shWords + (GG_A750_D3D_OFF_VS_GRAD / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_fs_grad(shWords + (GG_A750_D3D_OFF_FS_GRAD / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_populate_vb(vbWords, GG_A750_D3D_BO_BYTES / 4u);
                volatile uint32_t *bcWords =
                    (volatile uint32_t *)vbWords + (GG_A750_D3D_OFF_BREADCRUMB / 4u);
                for(uint32_t i = 0u; i < GG_A750_D3D_BC_COUNT; ++i)
                    bcWords[i] = 0u;
                for(uint32_t i = 0u; i < GG_A750_D3D_PIXELS; ++i)
                    rtWords[i] = GG_A750_D3D_SENTINEL;
                if(rc == GGU_OK &&
                   (!giulia_gpu_cache_publish(shWords, GG_A750_D3D_BO_BYTES) ||
                    !giulia_gpu_cache_publish(vbWords, GG_A750_D3D_BO_BYTES) ||
                    !giulia_gpu_cache_publish((const void *)rtWords, GG_A750_D3D_BO_BYTES))) {
                    rc = GGU_ERR_IO;
                }

                /* Pass A ("flat"): 64x64 2D clear + 3D flat triangle (0xff33aa55) + 13 CP breadcrumbs */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_draw3d_build_ib1_bc(ibWords, GG_A750_D3D_BO_BYTES / 4u, &pos,
                                                     shBo.iova + GG_A750_D3D_OFF_VS_FLAT,
                                                     shBo.iova + GG_A750_D3D_OFF_FS_FLAT,
                                                     vbBo.iova, rtBo.iova,
                                                     vbBo.iova + GG_A750_D3D_OFF_BREADCRUMB,
                                                     0, 1);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_D3D_BO_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "d3d_flat_submit", pos, (uint32_t)rtBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &flatSub, &flatWait);
                    }
                    gmuProbeBarrier();
                    bcMask = gg_a750_draw3d_read_bc_mask_vol(bcWords, &bcLast, &bcVal);
                    flatBg = rtWords[0];
                    flatCen = rtWords[GG_A750_D3D_SAMPLE_CEN_Y * GG_A750_D3D_WIDTH +
                                      GG_A750_D3D_SAMPLE_CEN_X];
                    if(rc == GGU_OK) {
                        flatVerified = 1u;
                        flatOk = (uint32_t)gg_a750_draw3d_verify_flat_vol(
                            rtWords, &flatLit, &flatInMis, &flatBgMis, &flatCrc);
                        a750RingCheckpoint(NULL, "d3d_flat_done", flatOk, flatLit);
                    }
                }

                /* Pass B ("grad"): 64x64 2D clear + 3D Gouraud RGB triangle (VPC + bary.f) */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_draw3d_build_ib1(ibWords, GG_A750_D3D_BO_BYTES / 4u, &pos,
                                                  shBo.iova + GG_A750_D3D_OFF_VS_GRAD,
                                                  shBo.iova + GG_A750_D3D_OFF_FS_GRAD,
                                                  vbBo.iova, rtBo.iova, 1, 0);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_D3D_BO_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "d3d_grad_submit", pos, (uint32_t)vbBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &gradSub, &gradWait);
                    }
                    gmuProbeBarrier();
                    gradBg = rtWords[0];
                    gradCen = rtWords[GG_A750_D3D_SAMPLE_CEN_Y * GG_A750_D3D_WIDTH +
                                      GG_A750_D3D_SAMPLE_CEN_X];
                    if(rc == GGU_OK) {
                        gradVerified = 1u;
                        gradRV = rtWords[GG_A750_D3D_SAMPLE_RV_Y * GG_A750_D3D_WIDTH +
                                         GG_A750_D3D_SAMPLE_RV_X];
                        gradGV = rtWords[GG_A750_D3D_SAMPLE_GV_Y * GG_A750_D3D_WIDTH +
                                         GG_A750_D3D_SAMPLE_GV_X];
                        gradBV = rtWords[GG_A750_D3D_SAMPLE_BV_Y * GG_A750_D3D_WIDTH +
                                         GG_A750_D3D_SAMPLE_BV_X];
                        gradOk = (uint32_t)gg_a750_draw3d_verify_grad_vol(
                            rtWords, &gradLit, &gradMis, &gradBgMis, &gradCrc);
                        a750RingCheckpoint(NULL, "d3d_grad_done", gradOk, gradLit);
                    }
                }

                if(rc == GGU_OK && (!flatOk || !gradOk))
                    rc = GGU_ERR_FAULT;
            }
        }

        if(liveLock) {
            IOLockLock(liveLock);
            if(liveState && liveState->online) {
                (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
                smmuGfsr = liveState->lastDiag.smmu_gfsr;
                cb0Fsr = liveState->lastDiag.cb0_fsr;
                cb0Far = liveState->lastDiag.cb0_far;
                rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
                tlbAfter = liveState->cb0.tlb_flushes;
                if(rc != GGU_OK)
                    a750LogGxHangDiag(&liveState->ringOps, &liveState->lastDiag, "draw3d");
            }
            IOLockUnlock(liveLock);
        }

        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
        IOFree(ctx, sizeof(*ctx));
    }

    if(!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 DRAW3D: bo ib=0x%llx sh=0x%llx vb=0x%llx rt=0x%llx bc=0x%llx tlb=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)shBo.iova,
          (unsigned long long)vbBo.iova, (unsigned long long)rtBo.iova,
          (unsigned long long)(vbBo.iova ? vbBo.iova + GG_A750_D3D_OFF_BREADCRUMB : 0u),
          (unsigned)tlbAfter);
    IOLog("GIULIA GPU A750 DRAW3D: bc last=%u/%u val=%#x mask=%#x\n",
          (unsigned)bcLast, (unsigned)GG_A750_D3D_BC_COUNT,
          (unsigned)bcVal, (unsigned)bcMask);
    if(flatVerified) {
        IOLog("GIULIA GPU A750 DRAW3D: flat ok=%u verified=1 lit=%u in_mis=%u bg_mis=%u bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)flatOk, (unsigned)flatLit, (unsigned)flatInMis, (unsigned)flatBgMis,
              (unsigned)flatBg, (unsigned)flatCen, (unsigned)flatCrc,
              (unsigned long long)flatSub.fence_seq64, (unsigned)flatWait.elapsed_us);
    } else {
        IOLog("GIULIA GPU A750 DRAW3D: flat ok=0 verified=0 lit=n/a in_mis=n/a bg_mis=n/a bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)flatBg, (unsigned)flatCen, (unsigned)flatCrc,
              (unsigned long long)flatSub.fence_seq64, (unsigned)flatWait.elapsed_us);
    }
    if(gradVerified) {
        IOLog("GIULIA GPU A750 DRAW3D: grad ok=%u verified=1 lit=%u mis=%u bg_mis=%u crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)gradOk, (unsigned)gradLit, (unsigned)gradMis, (unsigned)gradBgMis,
              (unsigned)gradCrc, (unsigned long long)gradSub.fence_seq64, (unsigned)gradWait.elapsed_us);
    } else {
        IOLog("GIULIA GPU A750 DRAW3D: grad ok=0 verified=0 lit=n/a mis=n/a bg_mis=n/a crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)gradCrc, (unsigned long long)gradSub.fence_seq64, (unsigned)gradWait.elapsed_us);
    }
    IOLog("GIULIA GPU A750 DRAW3D: grad_px bg=%#x c0=%#x r_vtx=%#x g_vtx=%#x b_vtx=%#x\n",
          (unsigned)gradBg, (unsigned)gradCen, (unsigned)gradRV, (unsigned)gradGV, (unsigned)gradBV);
    IOLog("GIULIA GPU A750 DRAW3D: status smmu=%#x cb0=%#x far=%#llx irq=%#x kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 DRAW3D: result=%s err=%d flat_ok=%u grad_ok=%u acceleration=0\n",
          (rc == GGU_OK && flatOk && gradOk) ? "ok" : "fail", rc,
          (unsigned)flatOk, (unsigned)gradOk);
    return (rc == GGU_OK && flatOk && gradOk) ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.tex`: Milestone G8 hardware textured
 * quad + Porter-Duff OVER alpha blending proof on Adreno 750v2 (0x43051401):
 *   Pass A ("opaque"): 64x64 2D clear (0xff101820) + 32x32 RGBA8 checkerboard
 *                      textured quad (ALPHA=255, TPL1 sam, 1024 lit px,
 *                      expected CRC=0xd0d7eb36).
 *   Pass B ("blend"):  64x64 2D clear (0xff101820) + translucent ALPHA=128 quad
 *                      Porter-Duff OVER blend via RB_MRT0_BLEND_CONTROL
 *                      (1024 lit px, expected CRC=0xeef18b7b). */
int GiuliaGPU::a750TexCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 TEX: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 TEX: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 TEX: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 TEX: result=fail err=-8 opaque_ok=0 blend_ok=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t opaqueOk = 0u, opaqueVerified = 0u, opaqueLit = 0u, opaqueInMis = 0u, opaqueBgMis = 0u;
    uint32_t opaqueBg = 0u, opaqueCen = 0u, opaqueCrc = 0u;
    uint32_t blendOk = 0u, blendVerified = 0u, blendLit = 0u, blendMis = 0u, blendBgMis = 0u;
    uint32_t blendBg = 0u, blendCen = 0u, blendCrc = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u, tlbAfter = 0u;
    uint64_t cb0Far = 0u;
    struct ggu_gem_new_rsp ibBo, shBo, vbBo, texBo, rtBo;
    struct ggu_submit_ib_rsp opaqueSub, blendSub;
    struct ggu_wait_fence_rsp opaqueWait, blendWait;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&shBo, 0, sizeof(shBo));
    memset(&vbBo, 0, sizeof(vbBo));
    memset(&texBo, 0, sizeof(texBo));
    memset(&rtBo, 0, sizeof(rtBo));
    memset(&opaqueSub, 0, sizeof(opaqueSub));
    memset(&blendSub, 0, sizeof(blendSub));
    memset(&opaqueWait, 0, sizeof(opaqueWait));
    memset(&blendWait, 0, sizeof(blendWait));

    if(ctx) {
        rc = ggu_ctx_init(ctx, 0x5500u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GG_A750_TEX_BO_BYTES;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &shBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &vbBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &texBo);
            if(rc == GGU_OK)
                rc = ggu_gem_new(ctx, &boOps, &nreq, &rtBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *shMem = a750KboGetMem(&kbo, ctx, shBo.handle);
            IOBufferMemoryDescriptor *vbMem = a750KboGetMem(&kbo, ctx, vbBo.handle);
            IOBufferMemoryDescriptor *texMem = a750KboGetMem(&kbo, ctx, texBo.handle);
            IOBufferMemoryDescriptor *rtMem = a750KboGetMem(&kbo, ctx, rtBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            uint32_t *shWords = shMem ? (uint32_t *)shMem->getBytesNoCopy() : NULL;
            uint32_t *vbWords = vbMem ? (uint32_t *)vbMem->getBytesNoCopy() : NULL;
            uint32_t *texWords = texMem ? (uint32_t *)texMem->getBytesNoCopy() : NULL;
            volatile uint32_t *rtWords = rtMem ? (volatile uint32_t *)rtMem->getBytesNoCopy() : NULL;
            if(!ibWords || !shWords || !vbWords || !texWords || !rtWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                /* Populate VS/FS ir3 shaders, 6-vertex quad VB, opaque/blend 32x32
                 * checkerboards, and TPL1 TEX_MEMOBJ / TEX_SAMP descriptors. */
                rc = gg_a750_tex_build_vs(shWords + (GG_A750_TEX_OFF_VS / 4u),
                                          GG_A750_TEX_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_fs(shWords + (GG_A750_TEX_OFF_FS / 4u),
                                              GG_A750_TEX_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_vb(vbWords, GG_A750_TEX_BO_BYTES / 4u);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_checkerboard(
                        texWords + (GG_A750_TEX_OFF_SRC_OPAQUE / 4u),
                        GG_A750_TEX_SRC_BYTES / 4u, GG_A750_TEX_ALPHA_OPAQUE);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_checkerboard(
                        texWords + (GG_A750_TEX_OFF_SRC_BLEND / 4u),
                        GG_A750_TEX_SRC_BYTES / 4u, GG_A750_TEX_ALPHA_HALF);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_const_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_CONST_OPAQUE / 4u),
                        GG_A750_TEX_CONST_DWORDS,
                        texBo.iova + GG_A750_TEX_OFF_SRC_OPAQUE,
                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                        GG_A750_TEX_SRC_PITCH_BYTES, GG_A750_FMT_8_8_8_8_UNORM);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_samp_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_SAMP_OPAQUE / 4u),
                        GG_A750_TEX_SAMP_DWORDS,
                        GG_A750_TEX_FILTER_NEAREST,
                        GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_const_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_CONST_BLEND / 4u),
                        GG_A750_TEX_CONST_DWORDS,
                        texBo.iova + GG_A750_TEX_OFF_SRC_BLEND,
                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                        GG_A750_TEX_SRC_PITCH_BYTES, GG_A750_FMT_8_8_8_8_UNORM);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_samp_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_SAMP_BLEND / 4u),
                        GG_A750_TEX_SAMP_DWORDS,
                        GG_A750_TEX_FILTER_NEAREST,
                        GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0);
                for(uint32_t i = 0u; i < GG_A750_TEX_RT_PIXELS; ++i)
                    rtWords[i] = GG_A750_D3D_SENTINEL;
                if(rc == GGU_OK &&
                   (!giulia_gpu_cache_publish(shWords, GG_A750_TEX_BO_BYTES) ||
                    !giulia_gpu_cache_publish(vbWords, GG_A750_TEX_BO_BYTES) ||
                    !giulia_gpu_cache_publish(texWords, GG_A750_TEX_BO_BYTES) ||
                    !giulia_gpu_cache_publish((const void *)rtWords, GG_A750_TEX_BO_BYTES))) {
                    rc = GGU_ERR_IO;
                }

                /* Pass A ("opaque"): 64x64 2D clear + opaque ALPHA=255 textured quad */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_tex_build_ib1(ibWords, GG_A750_TEX_BO_BYTES / 4u, &pos,
                                               shBo.iova + GG_A750_TEX_OFF_VS,
                                               shBo.iova + GG_A750_TEX_OFF_FS,
                                               vbBo.iova,
                                               texBo.iova + GG_A750_TEX_OFF_DESC_CONST_OPAQUE,
                                               texBo.iova + GG_A750_TEX_OFF_DESC_SAMP_OPAQUE,
                                               rtBo.iova, 0, 1);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_TEX_BO_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "tex_opaque_submit", pos, (uint32_t)rtBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &opaqueSub, &opaqueWait);
                    }
                    gmuProbeBarrier();
                    opaqueBg = rtWords[0];
                    opaqueCen = rtWords[32u * GG_A750_TEX_RT_WIDTH + 32u];
                    if(rc == GGU_OK) {
                        opaqueVerified = 1u;
                        opaqueOk = (uint32_t)gg_a750_tex_verify_opaque_vol(
                            rtWords, &opaqueLit, &opaqueInMis, &opaqueBgMis, &opaqueCrc);
                        a750RingCheckpoint(NULL, "tex_opaque_done", opaqueOk, opaqueLit);
                    }
                }

                /* Pass B ("blend"): 64x64 2D clear + ALPHA=128 Porter-Duff OVER blend */
                if(rc == GGU_OK) {
                    uint32_t pos = 0u;
                    rc = gg_a750_tex_build_ib1(ibWords, GG_A750_TEX_BO_BYTES / 4u, &pos,
                                               shBo.iova + GG_A750_TEX_OFF_VS,
                                               shBo.iova + GG_A750_TEX_OFF_FS,
                                               vbBo.iova,
                                               texBo.iova + GG_A750_TEX_OFF_DESC_CONST_BLEND,
                                               texBo.iova + GG_A750_TEX_OFF_DESC_SAMP_BLEND,
                                               rtBo.iova, 1, 0);
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_TEX_BO_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        gmuProbeBarrier();
                        a750RingCheckpoint(NULL, "tex_blend_submit", pos, (uint32_t)texBo.iova);
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &blendSub, &blendWait);
                    }
                    gmuProbeBarrier();
                    blendBg = rtWords[0];
                    blendCen = rtWords[32u * GG_A750_TEX_RT_WIDTH + 32u];
                    if(rc == GGU_OK) {
                        blendVerified = 1u;
                        blendOk = (uint32_t)gg_a750_tex_verify_blend_vol(
                            rtWords, &blendLit, &blendMis, &blendBgMis, &blendCrc);
                        a750RingCheckpoint(NULL, "tex_blend_done", blendOk, blendLit);
                    }
                }

                if(rc == GGU_OK && (!opaqueOk || !blendOk))
                    rc = GGU_ERR_FAULT;
            }
        }

        if(liveLock) {
            IOLockLock(liveLock);
            if(liveState && liveState->online) {
                (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
                smmuGfsr = liveState->lastDiag.smmu_gfsr;
                cb0Fsr = liveState->lastDiag.cb0_fsr;
                cb0Far = liveState->lastDiag.cb0_far;
                rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
                tlbAfter = liveState->cb0.tlb_flushes;
                if(rc != GGU_OK)
                    a750LogGxHangDiag(&liveState->ringOps, &liveState->lastDiag, "tex");
            }
            IOLockUnlock(liveLock);
        }

        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
        IOFree(ctx, sizeof(*ctx));
    }

    if(!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 TEX: bo ib=0x%llx sh=0x%llx vb=0x%llx tex=0x%llx rt=0x%llx tlb=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)shBo.iova,
          (unsigned long long)vbBo.iova, (unsigned long long)texBo.iova,
          (unsigned long long)rtBo.iova, (unsigned)tlbAfter);
    if(opaqueVerified) {
        IOLog("GIULIA GPU A750 TEX: opaque ok=%u verified=1 lit=%u in_mis=%u bg_mis=%u bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)opaqueOk, (unsigned)opaqueLit, (unsigned)opaqueInMis, (unsigned)opaqueBgMis,
              (unsigned)opaqueBg, (unsigned)opaqueCen, (unsigned)opaqueCrc,
              (unsigned long long)opaqueSub.fence_seq64, (unsigned)opaqueWait.elapsed_us);
    } else {
        IOLog("GIULIA GPU A750 TEX: opaque ok=0 verified=0 lit=n/a in_mis=n/a bg_mis=n/a bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)opaqueBg, (unsigned)opaqueCen, (unsigned)opaqueCrc,
              (unsigned long long)opaqueSub.fence_seq64, (unsigned)opaqueWait.elapsed_us);
    }
    if(blendVerified) {
        IOLog("GIULIA GPU A750 TEX: blend ok=%u verified=1 lit=%u mis=%u bg_mis=%u bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)blendOk, (unsigned)blendLit, (unsigned)blendMis, (unsigned)blendBgMis,
              (unsigned)blendBg, (unsigned)blendCen, (unsigned)blendCrc,
              (unsigned long long)blendSub.fence_seq64, (unsigned)blendWait.elapsed_us);
    } else {
        IOLog("GIULIA GPU A750 TEX: blend ok=0 verified=0 lit=n/a mis=n/a bg_mis=n/a bg=%#x c0=%#x crc=%#x fence=%llu elapsed=%uus\n",
              (unsigned)blendBg, (unsigned)blendCen, (unsigned)blendCrc,
              (unsigned long long)blendSub.fence_seq64, (unsigned)blendWait.elapsed_us);
    }
    IOLog("GIULIA GPU A750 TEX: status smmu=%#x cb0=%#x far=%#llx irq=%#x kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 TEX: result=%s err=%d opaque_ok=%u blend_ok=%u acceleration=0\n",
          (rc == GGU_OK && opaqueOk && blendOk) ? "ok" : "fail", rc,
          (unsigned)opaqueOk, (unsigned)blendOk);
    return (rc == GGU_OK && opaqueOk && blendOk) ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.present`: Milestone G9 live OLED
 * showcase. Executes all 4 real Adreno 750v2 hardware render passes inside
 * one persistent epoch (G7 flat 3D triangle, G7 Gouraud RGB 3D triangle,
 * G8 opaque textured quad, G8 Porter-Duff OVER blended quad), verifies each
 * output, and registers a persistent 2x2 6x-upscaled card (804x804 px centered
 * at 230,988) onto the live 1264x2780 BGRA8888 panel framebuffer via
 * giulia_screen_set_overlay_tile(). Zero automatic boot calls. */
int GiuliaGPU::a750PresentCommand()
{
    enum {
        PRESENT_SCALE = 6u,
        PRESENT_BORDER = 6u,
        PRESENT_TILE_PX = GG_A750_D3D_WIDTH * PRESENT_SCALE, /* 384 */
        PRESENT_GAP = 24u,
        PRESENT_CARD_X0 = 230u, /* (1264 - (2*384 + 24 + 12)) / 2 */
        PRESENT_CARD_Y0 = 988u, /* (2780 - (2*384 + 24 + 12)) / 2 */
        PRESENT_BORDER_BGRA = 0xffd8e2ecu
    };
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 PRESENT: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if(!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
       mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 PRESENT: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if(gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 PRESENT: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if(!wasOnline) {
        if(a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 PRESENT: result=fail err=-8 presented=0 fb_ok=0 acceleration=0\n");
            return 1;
        }
    }

    struct ggu_context *ctx = (struct ggu_context *)IOMalloc(sizeof(*ctx));
    uint32_t *tileBuf = (uint32_t *)IOMalloc(GG_A750_D3D_PIXELS * sizeof(uint32_t));
    struct gg_a750_kbo_table kbo;
    memset(&kbo, 0, sizeof(kbo));
    kbo.gpu = this;
    struct ggu_bo_ops boOps = { &kbo, a750KboAlloc, a750KboFree };

    int rc = GGU_ERR_NOMEM;
    uint32_t flatOk = 0u, gradOk = 0u, opaqueOk = 0u, blendOk = 0u;
    uint32_t flatCrc = 0u, gradCrc = 0u, opaqueCrc = 0u, blendCrc = 0u;
    uint32_t shownCount = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u, tlbAfter = 0u;
    uint64_t cb0Far = 0u;
    struct ggu_gem_new_rsp ibBo, shD3dBo, vbD3dBo, shTexBo, vbTexBo, texBo, rtBo;
    struct ggu_submit_ib_rsp sub;
    struct ggu_wait_fence_rsp wait;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&shD3dBo, 0, sizeof(shD3dBo));
    memset(&vbD3dBo, 0, sizeof(vbD3dBo));
    memset(&shTexBo, 0, sizeof(shTexBo));
    memset(&vbTexBo, 0, sizeof(vbTexBo));
    memset(&texBo, 0, sizeof(texBo));
    memset(&rtBo, 0, sizeof(rtBo));

    if(ctx && tileBuf) {
        rc = ggu_ctx_init(ctx, 0x5600u, GG_A750_BLIT_VA_START, GG_A750_BLIT_VA_SIZE, GGU_PAGE_SIZE);
        if(rc == GGU_OK) {
            struct ggu_gem_new_req nreq;
            memset(&nreq, 0, sizeof(nreq));
            nreq.size = GG_A750_D3D_BO_BYTES;
            nreq.flags = GGU_BO_WC;
            rc = ggu_gem_new(ctx, &boOps, &nreq, &ibBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &shD3dBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &vbD3dBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &shTexBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &vbTexBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &texBo);
            if(rc == GGU_OK) rc = ggu_gem_new(ctx, &boOps, &nreq, &rtBo);
        }
        if(rc == GGU_OK) {
            IOBufferMemoryDescriptor *ibMem = a750KboGetMem(&kbo, ctx, ibBo.handle);
            IOBufferMemoryDescriptor *shD3dMem = a750KboGetMem(&kbo, ctx, shD3dBo.handle);
            IOBufferMemoryDescriptor *vbD3dMem = a750KboGetMem(&kbo, ctx, vbD3dBo.handle);
            IOBufferMemoryDescriptor *shTexMem = a750KboGetMem(&kbo, ctx, shTexBo.handle);
            IOBufferMemoryDescriptor *vbTexMem = a750KboGetMem(&kbo, ctx, vbTexBo.handle);
            IOBufferMemoryDescriptor *texMem = a750KboGetMem(&kbo, ctx, texBo.handle);
            IOBufferMemoryDescriptor *rtMem = a750KboGetMem(&kbo, ctx, rtBo.handle);
            uint32_t *ibWords = ibMem ? (uint32_t *)ibMem->getBytesNoCopy() : NULL;
            uint32_t *shD3d = shD3dMem ? (uint32_t *)shD3dMem->getBytesNoCopy() : NULL;
            uint32_t *vbD3d = vbD3dMem ? (uint32_t *)vbD3dMem->getBytesNoCopy() : NULL;
            uint32_t *shTex = shTexMem ? (uint32_t *)shTexMem->getBytesNoCopy() : NULL;
            uint32_t *vbTex = vbTexMem ? (uint32_t *)vbTexMem->getBytesNoCopy() : NULL;
            uint32_t *texWords = texMem ? (uint32_t *)texMem->getBytesNoCopy() : NULL;
            volatile uint32_t *rtWords = rtMem ? (volatile uint32_t *)rtMem->getBytesNoCopy() : NULL;
            if(!ibWords || !shD3d || !vbD3d || !shTex || !vbTex || !texWords || !rtWords) {
                rc = GGU_ERR_NOMEM;
            } else {
                rc = gg_a750_draw3d_build_vs_flat(shD3d + (GG_A750_D3D_OFF_VS_FLAT / 4u),
                                                  GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_fs_flat(shD3d + (GG_A750_D3D_OFF_FS_FLAT / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_vs_grad(shD3d + (GG_A750_D3D_OFF_VS_GRAD / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_build_fs_grad(shD3d + (GG_A750_D3D_OFF_FS_GRAD / 4u),
                                                      GG_A750_D3D_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_draw3d_populate_vb(vbD3d, GG_A750_D3D_BO_BYTES / 4u);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_vs(shTex + (GG_A750_TEX_OFF_VS / 4u),
                                              GG_A750_TEX_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_fs(shTex + (GG_A750_TEX_OFF_FS / 4u),
                                              GG_A750_TEX_SHADER_DWORDS);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_vb(vbTex, GG_A750_TEX_BO_BYTES / 4u);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_checkerboard(
                        texWords + (GG_A750_TEX_OFF_SRC_OPAQUE / 4u),
                        GG_A750_TEX_SRC_BYTES / 4u, GG_A750_TEX_ALPHA_OPAQUE);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_populate_checkerboard(
                        texWords + (GG_A750_TEX_OFF_SRC_BLEND / 4u),
                        GG_A750_TEX_SRC_BYTES / 4u, GG_A750_TEX_ALPHA_HALF);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_const_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_CONST_OPAQUE / 4u),
                        GG_A750_TEX_CONST_DWORDS,
                        texBo.iova + GG_A750_TEX_OFF_SRC_OPAQUE,
                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                        GG_A750_TEX_SRC_PITCH_BYTES, GG_A750_FMT_8_8_8_8_UNORM);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_samp_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_SAMP_OPAQUE / 4u),
                        GG_A750_TEX_SAMP_DWORDS,
                        GG_A750_TEX_FILTER_NEAREST,
                        GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_const_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_CONST_BLEND / 4u),
                        GG_A750_TEX_CONST_DWORDS,
                        texBo.iova + GG_A750_TEX_OFF_SRC_BLEND,
                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                        GG_A750_TEX_SRC_PITCH_BYTES, GG_A750_FMT_8_8_8_8_UNORM);
                if(rc == GGU_OK)
                    rc = gg_a750_tex_build_samp_desc(
                        texWords + (GG_A750_TEX_OFF_DESC_SAMP_BLEND / 4u),
                        GG_A750_TEX_SAMP_DWORDS,
                        GG_A750_TEX_FILTER_NEAREST,
                        GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0);
                if(rc == GGU_OK &&
                   (!giulia_gpu_cache_publish(shD3d, GG_A750_D3D_BO_BYTES) ||
                    !giulia_gpu_cache_publish(vbD3d, GG_A750_D3D_BO_BYTES) ||
                    !giulia_gpu_cache_publish(shTex, GG_A750_TEX_BO_BYTES) ||
                    !giulia_gpu_cache_publish(vbTex, GG_A750_TEX_BO_BYTES) ||
                    !giulia_gpu_cache_publish(texWords, GG_A750_TEX_BO_BYTES))) {
                    rc = GGU_ERR_IO;
                }

                const unsigned tileX[4] = {
                    PRESENT_CARD_X0 + PRESENT_BORDER,
                    PRESENT_CARD_X0 + PRESENT_BORDER + PRESENT_TILE_PX + PRESENT_GAP,
                    PRESENT_CARD_X0 + PRESENT_BORDER,
                    PRESENT_CARD_X0 + PRESENT_BORDER + PRESENT_TILE_PX + PRESENT_GAP
                };
                const unsigned tileY[4] = {
                    PRESENT_CARD_Y0 + PRESENT_BORDER,
                    PRESENT_CARD_Y0 + PRESENT_BORDER,
                    PRESENT_CARD_Y0 + PRESENT_BORDER + PRESENT_TILE_PX + PRESENT_GAP,
                    PRESENT_CARD_Y0 + PRESENT_BORDER + PRESENT_TILE_PX + PRESENT_GAP
                };

                for(unsigned pass = 0u; pass < 4u && rc == GGU_OK; ++pass) {
                    uint32_t pos = 0u, lit = 0u, inMis = 0u, bgMis = 0u, crc = 0u;
                    uint32_t passOk = 0u;
                    for(uint32_t i = 0u; i < GG_A750_D3D_PIXELS; ++i)
                        rtWords[i] = GG_A750_D3D_SENTINEL;
                    if(!giulia_gpu_cache_publish((const void *)rtWords, GG_A750_D3D_BO_BYTES)) {
                        rc = GGU_ERR_IO;
                        break;
                    }
                    if(pass == 0u) {
                        rc = gg_a750_draw3d_build_ib1_bc(ibWords, GG_A750_D3D_BO_BYTES / 4u, &pos,
                                                         shD3dBo.iova + GG_A750_D3D_OFF_VS_FLAT,
                                                         shD3dBo.iova + GG_A750_D3D_OFF_FS_FLAT,
                                                         vbD3dBo.iova, rtBo.iova,
                                                         vbD3dBo.iova + GG_A750_D3D_OFF_BREADCRUMB,
                                                         0, 1);
                    } else if(pass == 1u) {
                        rc = gg_a750_draw3d_build_ib1(ibWords, GG_A750_D3D_BO_BYTES / 4u, &pos,
                                                      shD3dBo.iova + GG_A750_D3D_OFF_VS_GRAD,
                                                      shD3dBo.iova + GG_A750_D3D_OFF_FS_GRAD,
                                                      vbD3dBo.iova, rtBo.iova, 1, 0);
                    } else if(pass == 2u) {
                        rc = gg_a750_tex_build_ib1(ibWords, GG_A750_TEX_BO_BYTES / 4u, &pos,
                                                   shTexBo.iova + GG_A750_TEX_OFF_VS,
                                                   shTexBo.iova + GG_A750_TEX_OFF_FS,
                                                   vbTexBo.iova,
                                                   texBo.iova + GG_A750_TEX_OFF_DESC_CONST_OPAQUE,
                                                   texBo.iova + GG_A750_TEX_OFF_DESC_SAMP_OPAQUE,
                                                   rtBo.iova, 0, 1);
                    } else {
                        rc = gg_a750_tex_build_ib1(ibWords, GG_A750_TEX_BO_BYTES / 4u, &pos,
                                                   shTexBo.iova + GG_A750_TEX_OFF_VS,
                                                   shTexBo.iova + GG_A750_TEX_OFF_FS,
                                                   vbTexBo.iova,
                                                   texBo.iova + GG_A750_TEX_OFF_DESC_CONST_BLEND,
                                                   texBo.iova + GG_A750_TEX_OFF_DESC_SAMP_BLEND,
                                                   rtBo.iova, 1, 0);
                    }
                    if(rc == GGU_OK && !giulia_gpu_cache_publish(ibWords, GG_A750_D3D_BO_BYTES))
                        rc = GGU_ERR_IO;
                    if(rc == GGU_OK) {
                        memset(&sub, 0, sizeof(sub));
                        memset(&wait, 0, sizeof(wait));
                        gmuProbeBarrier();
                        rc = a750LiveSubmitAndWait(this, ctx, ibBo.handle, ibBo.iova, pos,
                                                   &sub, &wait);
                    }
                    if(rc != GGU_OK)
                        break;
                    gmuProbeBarrier();
                    if(pass == 0u) {
                        passOk = (uint32_t)gg_a750_draw3d_verify_flat_vol(rtWords, &lit, &inMis, &bgMis, &crc);
                        flatOk = passOk; flatCrc = crc;
                    } else if(pass == 1u) {
                        passOk = (uint32_t)gg_a750_draw3d_verify_grad_vol(rtWords, &lit, &inMis, &bgMis, &crc);
                        gradOk = passOk; gradCrc = crc;
                    } else if(pass == 2u) {
                        passOk = (uint32_t)gg_a750_tex_verify_opaque_vol(rtWords, &lit, &inMis, &bgMis, &crc);
                        opaqueOk = passOk; opaqueCrc = crc;
                    } else {
                        passOk = (uint32_t)gg_a750_tex_verify_blend_vol(rtWords, &lit, &inMis, &bgMis, &crc);
                        blendOk = passOk; blendCrc = crc;
                    }
                    if(passOk) {
                        for(uint32_t i = 0u; i < GG_A750_D3D_PIXELS; ++i)
                            tileBuf[i] = rtWords[i];
                        if(giulia_screen_set_overlay_tile(tileBuf,
                                                          GG_A750_D3D_WIDTH, GG_A750_D3D_HEIGHT,
                                                          tileX[pass], tileY[pass],
                                                          PRESENT_SCALE, PRESENT_BORDER,
                                                          PRESENT_BORDER_BGRA)) {
                            shownCount++;
                        }
                    }
                }
                if(rc == GGU_OK && (!flatOk || !gradOk || !opaqueOk || !blendOk))
                    rc = GGU_ERR_FAULT;
            }
        }

        if(liveLock) {
            IOLockLock(liveLock);
            if(liveState && liveState->online) {
                (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
                smmuGfsr = liveState->lastDiag.smmu_gfsr;
                cb0Fsr = liveState->lastDiag.cb0_fsr;
                cb0Far = liveState->lastDiag.cb0_far;
                rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
                tlbAfter = liveState->cb0.tlb_flushes;
                if(rc != GGU_OK)
                    a750LogGxHangDiag(&liveState->ringOps, &liveState->lastDiag, "present");
            }
            IOLockUnlock(liveLock);
        }

        (void)ggu_ctx_teardown(ctx, &boOps, NULL);
    }
    if(tileBuf) IOFree(tileBuf, GG_A750_D3D_PIXELS * sizeof(uint32_t));
    if(ctx) IOFree(ctx, sizeof(*ctx));

    uint32_t allRendered = (flatOk && gradOk && opaqueOk && blendOk) ? 1u : 0u;
    uint32_t fbOk = (shownCount == 4u) ? 1u : 0u;
    uint32_t presentOk = (rc == GGU_OK && allRendered && fbOk) ? 1u : 0u;
    if(!presentOk)
        giulia_screen_clear_overlay();

    if(!wasOnline && isLiveOnline()) {
        if(presentOk && liveLock) {
            /* Tear down temporary GX/CB0 epoch while keeping the registered
             * 2x2 showcase overlay active until gpu.a750.present.clear or
             * manual gpu.a750.offline. */
            IOLockLock(liveLock);
            if(liveState && liveState->online)
                (void)a750OfflineLocked(false);
            IOLockUnlock(liveLock);
        } else {
            (void)a750OfflineCommand();
        }
    }

    IOLog("GIULIA GPU A750 PRESENT: layout=2x2 scale=%u border=%u card=%u,%u,804x804 tlb=%u\n",
          (unsigned)PRESENT_SCALE, (unsigned)PRESENT_BORDER,
          (unsigned)PRESENT_CARD_X0, (unsigned)PRESENT_CARD_Y0, (unsigned)tlbAfter);
    IOLog("GIULIA GPU A750 PRESENT: tiles flat_ok=%u(crc=%#x) grad_ok=%u(crc=%#x) opaque_ok=%u(crc=%#x) blend_ok=%u(crc=%#x)\n",
          (unsigned)flatOk, (unsigned)flatCrc, (unsigned)gradOk, (unsigned)gradCrc,
          (unsigned)opaqueOk, (unsigned)opaqueCrc, (unsigned)blendOk, (unsigned)blendCrc);
    IOLog("GIULIA GPU A750 PRESENT: fb shown=%u/4 overlay=%u status smmu=%#x cb0=%#x far=%#llx irq=%#x kept_online=%u\n",
          (unsigned)shownCount, (unsigned)presentOk, (unsigned)smmuGfsr, (unsigned)cb0Fsr,
          (unsigned long long)cb0Far, (unsigned)rbbmIrq,
          (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 PRESENT: result=%s err=%d presented=%u fb_ok=%u acceleration=0\n",
          presentOk ? "ok" : "fail", rc,
          (unsigned)allRendered, (unsigned)fbOk);
    return presentOk ? 0 : 1;
}

/* Explicit opt-in COM7 command `gpu.a750.present.clear`: disables the
 * persistent Milestone G9 OLED overlay and triggers a clean panel refresh. */
int GiuliaGPU::a750PresentClearCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if(!debug) {
        IOLog("GIULIA GPU A750 PRESENT CLEAR: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    giulia_screen_clear_overlay();
    IOLog("GIULIA GPU A750 PRESENT CLEAR: result=ok overlay=cleared\n");
    return 0;
}
#endif
