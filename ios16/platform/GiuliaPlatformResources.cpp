/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * The single kernel resource ledger. initialize() is process-context only.
 * All other operations allocate nothing and use an interrupt-disabled spin
 * lock around bounded ledger work. No hardware/provider call holds the lock.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif
#include "giulia_platform_resources.h"
#if defined(KERNEL) || defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
#include "giulia_scm_pas_probe.h"
#include "giulia_media_sensors_probe.h"
#endif

static struct gpr_broker platformResources;
static IOSimpleLock *platformResourcesLock;

static IOSimpleLock *platformLock(void)
{
    return __atomic_load_n(&platformResourcesLock,__ATOMIC_ACQUIRE);
}

extern "C" int gpr_global_initialize(void)
{
    if(platformLock())return GPR_OK;
    /* IOSimpleLockAlloc may block: this explicit entry is called only from
     * service initialization, never from owns(), an IRQ or an atomic path. */
    IOSimpleLock *candidate=IOSimpleLockAlloc();
    if(!candidate)return GPR_CAPACITY;
    IOSimpleLock *empty=NULL;
    if(!__atomic_compare_exchange_n(&platformResourcesLock,&empty,candidate,false,
        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))IOSimpleLockFree(candidate);
    return GPR_OK;
}

extern "C" const char *giulia_platform_resources_identity(void)
{ return "GIULIA PLATFORM: resource broker ABI=1;"; }

#define GPR_LOCKED(expression,failure) \
    IOSimpleLock *lock=platformLock(); \
    if(!lock)return failure; \
    IOInterruptState irqState=IOSimpleLockLockDisableInterrupt(lock); \
    int result=(expression); \
    IOSimpleLockUnlockEnableInterrupt(lock,irqState); \
    return result

extern "C" int gpr_global_open_epoch(const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_open_epoch(&platformResources,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_retire_epoch(const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_retire_epoch(&platformResources,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_claim(const struct gpr_key *key,const void *owner,uint64_t epoch,
    unsigned flags,uint64_t vote,struct gpr_token *token)
{ GPR_LOCKED(gpr_claim(&platformResources,key,owner,epoch,flags,vote,token),GPR_CAPACITY); }
extern "C" int gpr_global_owns(const struct gpr_token *token,const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_owns(&platformResources,token,owner,epoch),0); }
extern "C" int gpr_global_release(const struct gpr_token *token,const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_release(&platformResources,token,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_mark_dma(const struct gpr_token *token,const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_mark_dma(&platformResources,token,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_quiesce(const struct gpr_token *token,const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_quiesce(&platformResources,token,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_quarantine(const struct gpr_token *token,const void *owner,uint64_t epoch)
{ GPR_LOCKED(gpr_quarantine(&platformResources,token,owner,epoch),GPR_CAPACITY); }
extern "C" int gpr_global_transfer_begin(const struct gpr_token *token,const void *owner,uint64_t epoch,unsigned domain)
{ GPR_LOCKED(gpr_transfer_begin(&platformResources,token,owner,epoch,domain),GPR_CAPACITY); }
extern "C" int gpr_global_transfer_complete(const struct gpr_token *token,const void *owner,uint64_t epoch,unsigned outcome)
{ GPR_LOCKED(gpr_transfer_complete(&platformResources,token,owner,epoch,outcome),GPR_CAPACITY); }
extern "C" int gpr_global_vote_update(const struct gpr_token *token,const void *owner,uint64_t epoch,uint64_t vote,uint64_t *total)
{ GPR_LOCKED(gpr_vote_update(&platformResources,token,owner,epoch,vote,total),GPR_CAPACITY); }
extern "C" int gpr_global_aggregate(const struct gpr_key *key,uint64_t *total)
{ GPR_LOCKED(gpr_aggregate(&platformResources,key,total),GPR_CAPACITY); }
#undef GPR_LOCKED

static unsigned legacyKeys(unsigned client,struct gpr_key keys[2],unsigned *flags)
{
    if(client<1 || client>3)return 0;
    const struct gpr_key mproc={GPR_IPCC,GPR_IPCC_MPROC_DOMAIN,0,0,UINT64_C(0x406000),UINT64_C(0x1000)};
    keys[0]=mproc;*flags=0;
    if(client==1){*flags=GPR_IPCC_SHARED_ROUTE;return 1;} /* Transactions use the exclusive GPR_QMP lease. */
    if(client==2) {
        keys[0].id=3;keys[1]=keys[0];keys[1].subid=2;
        return 2; /* ADSP GLINK and SMP2P, distinct from modem client 2. */
    }
    keys[0].base=UINT64_C(0x400000);keys[0].bytes=UINT64_C(0x140000);
    *flags=GPR_IPCC_APERTURE;return 1; /* Complete existing GMU IPC mapping. */
}

static int legacyToken(const struct gpr_key *key,const void *owner,struct gpr_token *token)
{
    for(unsigned i=0;i<GPR_MAX_LEASES;i++) {
        const struct gpr_lease *lease=&platformResources.leases[i];
        if(lease->state && lease->owner==owner && lease->epoch==1 && gpr_key_equal(key,&lease->key)) {
            token->slot=i;token->serial=lease->serial;return 1;
        }
    }
    return 0;
}

extern "C" int gpr_global_legacy_ipcc_claim(unsigned client,const void *owner)
{
    struct gpr_key keys[2];struct gpr_token tokens[2];unsigned flags=0;
    unsigned count=legacyKeys(client,keys,&flags);
    if(!count || !owner)return 0;
    IOSimpleLock *lock=platformLock();if(!lock)return 0;
    IOInterruptState irqState=IOSimpleLockLockDisableInterrupt(lock);
    int result=gpr_open_epoch(&platformResources,owner,1);
    unsigned acquired=0;
    /* Unlike generic idempotent claims, a legacy claim must be new. */
    for(unsigned i=0;!result && i<count;i++)
        if(legacyToken(&keys[i],owner,&tokens[i]))result=GPR_CONFLICT;
    for(unsigned i=0;!result && i<count;i++) {
        result=gpr_claim(&platformResources,&keys[i],owner,1,flags,0,&tokens[i]);
        if(!result)acquired++;
    }
    if(result)while(acquired) {
        acquired--;(void)gpr_release(&platformResources,&tokens[acquired],owner,1);
    }
    IOSimpleLockUnlockEnableInterrupt(lock,irqState);return result==GPR_OK;
}

extern "C" int gpr_global_legacy_ipcc_owns(unsigned client,const void *owner)
{
    struct gpr_key keys[2];struct gpr_token token;unsigned flags=0;
    unsigned count=legacyKeys(client,keys,&flags);
    if(!count || !owner)return 0;
    IOSimpleLock *lock=platformLock();if(!lock)return 0;
    IOInterruptState irqState=IOSimpleLockLockDisableInterrupt(lock);int result=1;
    for(unsigned i=0;i<count;i++)if(!legacyToken(&keys[i],owner,&token) ||
        !gpr_owns(&platformResources,&token,owner,1))result=0;
    IOSimpleLockUnlockEnableInterrupt(lock,irqState);return result;
}

extern "C" int gpr_global_legacy_ipcc_release(unsigned client,const void *owner)
{
    struct gpr_key keys[2];struct gpr_token tokens[2];unsigned flags=0;
    unsigned count=legacyKeys(client,keys,&flags);
    if(!count || !owner)return 0;
    IOSimpleLock *lock=platformLock();if(!lock)return 0;
    IOInterruptState irqState=IOSimpleLockLockDisableInterrupt(lock);int result=1;
    /* Validate the whole bundle before mutating either audio channel. */
    for(unsigned i=0;i<count;i++) {
        if(!legacyToken(&keys[i],owner,&tokens[i]) ||
           !gpr_owns(&platformResources,&tokens[i],owner,1)) {result=0;continue;}
        const struct gpr_lease *lease=&platformResources.leases[tokens[i].slot];
        if(lease->dma_active || lease->access_domain!=GPR_LOCAL_DOMAIN)result=0;
    }
    if(result)for(unsigned i=0;i<count;i++)
        (void)gpr_release(&platformResources,&tokens[i],owner,1);
    IOSimpleLockUnlockEnableInterrupt(lock,irqState);return result;
}

#if defined(KERNEL) || defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
static unsigned platformTerminalBusy;

struct GiuliaSmemRoCtx {
    uintptr_t base;
    uint32_t  bytes;
};

struct GiuliaIpccRoCtx {
    uintptr_t ipcc_base;
    uint32_t  ipcc_bytes;
    uintptr_t hwlock_base;
    uint32_t  hwlock_bytes;
};

#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
static int giulia_platform_smc_delay_ms(void *cookie, unsigned ms)
{
    (void)cookie;
    IOSleep(ms);
    return 0;
}
#endif

static int giulia_smem_ro_read_bytes(void *cookie, uint32_t offset, void *dst, uint32_t bytes)
{
    const struct GiuliaSmemRoCtx *ctx = (const struct GiuliaSmemRoCtx *)cookie;
    if (!ctx || !ctx->base || !dst) {
        return -1;
    }
    if (offset > ctx->bytes || bytes > ctx->bytes - offset) {
        return -1;
    }
    uint8_t *out = (uint8_t *)dst;
    uint32_t pos = 0u;
    while (pos < bytes) {
        uint32_t cur = offset + pos;
        uint32_t aligned = cur & ~3u;
        uint32_t lane = cur & 3u;
        if (aligned > ctx->bytes - 4u) {
            return -1;
        }
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
        uint32_t word = gspp_aarch64_mmio_read32(ctx->base, aligned);
#else
        uint32_t word = *(const volatile uint32_t *)(ctx->base + (uintptr_t)aligned);
#endif
        while (lane < 4u && pos < bytes) {
            out[pos++] = (uint8_t)((word >> (lane * 8u)) & 0xffu);
            lane++;
        }
    }
    return 0;
}

static void giulia_smem_ro_barrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#endif
}

static int giulia_ipcc_ro_read32(void *cookie, uint32_t offset, uint32_t *value)
{
    const struct GiuliaIpccRoCtx *ctx = (const struct GiuliaIpccRoCtx *)cookie;
    if (!ctx || !ctx->ipcc_base || !value || (offset & 3u) != 0u ||
        ctx->ipcc_bytes < 4u || offset > ctx->ipcc_bytes - 4u) {
        return -1;
    }
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
    *value = gspp_aarch64_mmio_read32(ctx->ipcc_base, offset);
#else
    *value = *(const volatile uint32_t *)(ctx->ipcc_base + (uintptr_t)offset);
#endif
    return 0;
}

static int giulia_ipcc_ro_hwlock32(void *cookie, uint32_t *value)
{
    const struct GiuliaIpccRoCtx *ctx = (const struct GiuliaIpccRoCtx *)cookie;
    if (!ctx || !ctx->hwlock_base || !value || ctx->hwlock_bytes < 4u) {
        return -1;
    }
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
    *value = gspp_aarch64_mmio_read32(ctx->hwlock_base, 0u);
#else
    *value = *(const volatile uint32_t *)(ctx->hwlock_base);
#endif
    return 0;
}

static void giulia_platform_pas_probe_run(void)
{
    struct gspp_pas_report rep;
    gspp_zero(&rep, sizeof(rep));
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
    const struct gspp_smc_ops ops = {
        NULL,
        gspp_aarch64_smc_call,
        giulia_platform_smc_delay_ms
    };
    (void)gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep);
#else
    rep.result = GSPP_E_UNAVAILABLE;
#endif
    char line[512];
    if (giulia_platform_pas_format_status(&rep, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
}

static void giulia_platform_smem_status_run(void)
{
    struct gspp_smem_ipc_report rep;
    gspp_zero(&rep, sizeof(rep));
    rep.smem_phys = GSPP_SMEM_PHYS;
    rep.smem_bytes = GSPP_SMEM_BYTES;
    rep.smem_result = GSPP_E_IO;
    rep.ipcc_result = GSPP_E_IO;

    /* Map SMEM (0x81d00000, 2 MiB) strictly read-only after verifying zero
     * overlap with Gunyah hypervisor memory [0x80000000, 0x80e00000), and
     * release both map & descriptor immediately so zero mappings persist. */
    if (gspp_validate_smem_span(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES) == GSPP_OK) {
        IOMemoryDescriptor *smemDesc = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GSPP_SMEM_PHYS, (IOByteCount)GSPP_SMEM_BYTES, kIODirectionIn);
        IOMemoryMap *smemMap = smemDesc
            ? smemDesc->map(kIOMapReadOnly | kIOMapInhibitCache)
            : NULL;
        if (smemMap && smemMap->getVirtualAddress() != 0 &&
            smemMap->getLength() >= (IOByteCount)GSPP_SMEM_BYTES) {
            struct GiuliaSmemRoCtx smemCtx = {
                (uintptr_t)smemMap->getVirtualAddress(),
                GSPP_SMEM_BYTES
            };
            const struct gspp_smem_ro_io smemIo = {
                &smemCtx,
                giulia_smem_ro_read_bytes,
                giulia_smem_ro_barrier
            };
            (void)gspp_inspect_smem_ro(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES, &smemIo, &rep);
        }
        OSSafeReleaseNULL(smemMap);
        OSSafeReleaseNULL(smemDesc);
    }

    /* Map IPCC MPROC (0x00406000, 4 KiB) & TCSR SMEM HWLock #3 (0x01f43000,
     * 4 KiB) strictly read-only with allow_recv_peek=0; release immediately. */
    IOMemoryDescriptor *ipccDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GSPP_IPCC_MPROC_PHYS, (IOByteCount)GSPP_IPCC_MPROC_BYTES, kIODirectionIn);
    IOMemoryMap *ipccMap = ipccDesc
        ? ipccDesc->map(kIOMapReadOnly | kIOMapInhibitCache)
        : NULL;
    IOMemoryDescriptor *hwlDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GSPP_TCSR_SMEM_HWLOCK_PHYS, (IOByteCount)0x1000u, kIODirectionIn);
    IOMemoryMap *hwlMap = hwlDesc
        ? hwlDesc->map(kIOMapReadOnly | kIOMapInhibitCache)
        : NULL;

    if (ipccMap && ipccMap->getVirtualAddress() != 0 &&
        ipccMap->getLength() >= (IOByteCount)GSPP_IPCC_MPROC_BYTES) {
        struct GiuliaIpccRoCtx ipccCtx = {
            (uintptr_t)ipccMap->getVirtualAddress(),
            GSPP_IPCC_MPROC_BYTES,
            (hwlMap && hwlMap->getVirtualAddress() != 0 && hwlMap->getLength() >= 4u)
                ? (uintptr_t)hwlMap->getVirtualAddress()
                : (uintptr_t)0,
            (hwlMap && hwlMap->getLength() >= 4u) ? 0x1000u : 0u
        };
        const struct gspp_ipcc_ro_io ipccIo = {
            &ipccCtx,
            giulia_ipcc_ro_read32,
            ipccCtx.hwlock_base ? giulia_ipcc_ro_hwlock32 : NULL
        };
        (void)gspp_inspect_ipcc_ro(&ipccIo, 0u, &rep);
    } else {
        rep.ipcc_result = GSPP_E_IO;
    }
    OSSafeReleaseNULL(hwlMap);
    OSSafeReleaseNULL(hwlDesc);
    OSSafeReleaseNULL(ipccMap);
    OSSafeReleaseNULL(ipccDesc);

    char line[512];
    if (giulia_smem_ipc_format_status(&rep, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
}

#define GIULIA_MEDIA_GCC_MAP_BYTES  0x54000u
#define GIULIA_MEDIA_TLMM_PIN_COUNT 16u

struct GiuliaRoAperture {
    IOMemoryDescriptor *desc;
    IOMemoryMap *map;
    uintptr_t base;
    uint32_t bytes;
    uint8_t failed;
};

struct GiuliaMediaRoCtx {
    struct GiuliaRoAperture spaces[GMSP_SPACE_COUNT];
    struct GiuliaRoAperture tlmm_pins[GIULIA_MEDIA_TLMM_PIN_COUNT];
};

static int giulia_media_tlmm_slot(uint32_t gpio)
{
    static const uint8_t allowed[GIULIA_MEDIA_TLMM_PIN_COUNT] = {
        GMSP_CAM0_GPIO_MCLK1, GMSP_CAM0_GPIO_RST1,
        GMSP_CAM1_GPIO_MCLK2, GMSP_CAM1_GPIO_RST2,
        GMSP_CAM2_GPIO_MCLK0, GMSP_CAM2_GPIO_RST5,
        GMSP_CAM3_GPIO_MCLK4, GMSP_CAM3_GPIO_RST4,
        GMSP_CAM3_GPIO_SDA,   GMSP_CAM3_GPIO_SCL,
        GMSP_NFC_GPIO_SDA,    GMSP_NFC_GPIO_SCL,
        GMSP_NFC_GPIO_VEN,    GMSP_NFC_GPIO_CLKREQ,
        GMSP_NFC_GPIO_IRQ,    GMSP_NFC_GPIO_VBAT
    };
    for (unsigned i = 0u; i < GIULIA_MEDIA_TLMM_PIN_COUNT; i++) {
        if ((uint32_t)allowed[i] == gpio) {
            return (int)i;
        }
    }
    return -1;
}

static void giulia_ro_aperture_close(struct GiuliaRoAperture *slot)
{
    if (!slot) {
        return;
    }
    OSSafeReleaseNULL(slot->map);
    OSSafeReleaseNULL(slot->desc);
    slot->base = 0u;
    slot->bytes = 0u;
    slot->failed = 0u;
}

static int giulia_ro_aperture_open(struct GiuliaRoAperture *slot, uint64_t phys, uint32_t bytes)
{
    if (!slot || gmsp_validate_phys_span(phys, bytes) != GMSP_OK) {
        return -1;
    }
    if (slot->base) {
        return (slot->bytes >= bytes) ? 0 : -1;
    }
    if (slot->failed) {
        return -1;
    }
    slot->desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)phys, (IOByteCount)bytes, kIODirectionIn);
    slot->map = slot->desc
        ? slot->desc->map(kIOMapReadOnly | kIOMapInhibitCache)
        : NULL;
    if (!slot->map || slot->map->getVirtualAddress() == 0 ||
        slot->map->getLength() < (IOByteCount)bytes) {
        giulia_ro_aperture_close(slot);
        slot->failed = 1u;
        return -1;
    }
    slot->base = (uintptr_t)slot->map->getVirtualAddress();
    slot->bytes = bytes;
    return 0;
}

static int giulia_media_ro_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *value)
{
    struct GiuliaMediaRoCtx *ctx = (struct GiuliaMediaRoCtx *)cookie;
    if (!ctx || !value || gmsp_validate_mmio_access(space, offset) != GMSP_OK) {
        return -1;
    }
    struct GiuliaRoAperture *slot = NULL;
    uint64_t phys = 0u;
    uint32_t map_bytes = 0u;
    uint32_t reg_off = 0u;
    if (space == GMSP_SPACE_TLMM) {
        uint32_t gpio = offset / GMSP_TLMM_STRIDE;
        uint32_t pin_off = offset % GMSP_TLMM_STRIDE;
        int pin_idx = giulia_media_tlmm_slot(gpio);
        if (pin_idx < 0 ||
            (pin_off != GMSP_TLMM_CFG_OFF && pin_off != GMSP_TLMM_IO_OFF)) {
            return -1;
        }
        slot = &ctx->tlmm_pins[(unsigned)pin_idx];
        phys = GMSP_TLMM_GPIO_PHYS + (uint64_t)gpio * (uint64_t)GMSP_TLMM_STRIDE;
        map_bytes = GMSP_TLMM_STRIDE;
        reg_off = pin_off;
    } else {
        const struct gmsp_aperture_info *info = gmsp_aperture_desc(space);
        if (!info || space >= GMSP_SPACE_COUNT) {
            return -1;
        }
        slot = &ctx->spaces[space];
        phys = info->phys;
        map_bytes = (space == GMSP_SPACE_GCC && info->bytes > GIULIA_MEDIA_GCC_MAP_BYTES)
            ? GIULIA_MEDIA_GCC_MAP_BYTES
            : info->bytes;
        reg_off = offset;
    }
    if (map_bytes < 4u || reg_off > map_bytes - 4u) {
        return -1;
    }
    if (giulia_ro_aperture_open(slot, phys, map_bytes) != 0) {
        return -1;
    }
#if defined(__aarch64__) && !defined(GMSP_HOST_TEST)
    *value = gmsp_aarch64_mmio_read32(slot->base, reg_off);
#else
    *value = *(const volatile uint32_t *)(slot->base + (uintptr_t)reg_off);
#endif
    return 0;
}

static void giulia_media_ro_ctx_release(struct GiuliaMediaRoCtx *ctx)
{
    if (!ctx) {
        return;
    }
    for (unsigned i = 0u; i < GMSP_SPACE_COUNT; i++) {
        giulia_ro_aperture_close(&ctx->spaces[i]);
    }
    for (unsigned i = 0u; i < GIULIA_MEDIA_TLMM_PIN_COUNT; i++) {
        giulia_ro_aperture_close(&ctx->tlmm_pins[i]);
    }
}

static void giulia_platform_media_status_run(void)
{
    struct GiuliaMediaRoCtx ctx;
    gmsp_zero(&ctx, sizeof(ctx));
    struct gmsp_report rep;
    gmsp_zero(&rep, sizeof(rep));

    const struct gmsp_mmio_ro_io mediaIo = {
        &ctx,
        giulia_media_ro_read32
    };
    (void)gmsp_probe_all_ro(&mediaIo, &rep);
    giulia_media_ro_ctx_release(&ctx);

    char line[512];
    if (giulia_media_sensors_format_status(&rep, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA MEDIA: clks(vid_ahb=0x%x,cam_ahb=0x%x,qup1=0x%x/0x%x/0x%x,v1=0x%x,qup2=0x%x/0x%x/0x%x,v2=0x%x) nfc_pins(sda32=m%u/%u,scl33=m%u/%u,ven34=m%u/%u,irq75=%u,vbat177=%u) writes=0\n",
        (unsigned)rep.iris.gcc_video_ahb,
        (unsigned)rep.camera.gcc_cam_ahb,
        (unsigned)rep.nfc.geni.gcc_m_ahb,
        (unsigned)rep.nfc.geni.gcc_s_ahb,
        (unsigned)rep.nfc.geni.gcc_se_clk,
        (unsigned)rep.nfc.geni.gcc_vote,
        (unsigned)rep.camera.front_i2c3.gcc_m_ahb,
        (unsigned)rep.camera.front_i2c3.gcc_s_ahb,
        (unsigned)rep.camera.front_i2c3.gcc_se_clk,
        (unsigned)rep.camera.front_i2c3.gcc_vote,
        (unsigned)rep.nfc.pin_sda.func_sel, (unsigned)rep.nfc.pin_sda.in_level,
        (unsigned)rep.nfc.pin_scl.func_sel, (unsigned)rep.nfc.pin_scl.in_level,
        (unsigned)rep.nfc.pin_ven.func_sel, (unsigned)rep.nfc.ven_high,
        (unsigned)rep.nfc.irq_high, (unsigned)rep.nfc.vbat_high);
}

extern "C" int giulia_platform_terminal(const char *cmd)
{
    if (!cmd) {
        return 0;
    }
    int is_pas = !strcmp(cmd, "platform.pas.probe");
    int is_smem = !strcmp(cmd, "platform.smem.status");
    int is_media = !strcmp(cmd, "platform.media.status");
    if (!is_pas && !is_smem && !is_media) {
        if (!strncmp(cmd, "platform.", 9)) {
            IOLog("GIULIA PLATFORM: rejected=invalid-command commands=platform.pas.probe,platform.smem.status,platform.media.status writes=0\n");
            return 1;
        }
        return 0;
    }
    if (__atomic_exchange_n(&platformTerminalBusy, 1u, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA PLATFORM: command=%s busy=1 writes=0\n", cmd);
        return 1;
    }
    if (is_pas) {
        giulia_platform_pas_probe_run();
    } else if (is_smem) {
        giulia_platform_smem_status_run();
    } else {
        giulia_platform_media_status_run();
    }
    __atomic_store_n(&platformTerminalBusy, 0u, __ATOMIC_RELEASE);
    return 1;
}
#endif /* KERNEL || GIULIA_PLATFORM_TERMINAL_HOST_TEST */
#endif
