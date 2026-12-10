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
#endif
