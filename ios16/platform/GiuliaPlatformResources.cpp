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
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread.h>
#include <mach-o/loader.h>
#endif
#include <pexpert/pexpert.h>
#ifndef UINT16_C
#define UINT16_C(x) ((uint16_t)(x##U))
#endif
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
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
#include "../media/giulia_iris_vpu_pas.h"
#include "../media/giulia_iris_vpu_hevc.h"
#include "../camera/giulia_camera_icp_pas.h"
#include "../camera/giulia_camera_cci.h"
#include "../camera/giulia_camera_sensors.h"
#endif

#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
extern "C" {
    extern unsigned long gPhysBase, gPhysSize, gVirtBase;
    extern void giulia_vpu_notify_hw_state(uint32_t hwVersion, uint32_t pasOnline,
                                           const char *fwVer,
                                           uint32_t incPasBoot, uint32_t incSmmu,
                                           uint32_t incFrame, uint32_t inBytes,
                                           uint32_t outBytes, uint32_t elapsedUs);
}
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

/* ---- Wave 8D: Double-opt-in live NFC (0x28) & Iris VPU (0x0aaf0000/0x0aa00000) probes ----
 * Strictly requires BOTH giulia_debug=1 AND giulia_media_probe=1.
 * Completely separate from platform.media.status (which remains 100% kIOMapReadOnly / writes=0).
 */
struct GiuliaRwAperture {
    IOMemoryDescriptor *desc;
    IOMemoryMap *map;
    uintptr_t base;
    uint32_t bytes;
    uint8_t writable;
    uint8_t failed;
};

struct GiuliaMediaRwCtx {
    struct GiuliaRwAperture spaces[GMSP_SPACE_COUNT];
    struct GiuliaRwAperture tlmm_pins[GIULIA_MEDIA_TLMM_PIN_COUNT];
};

static int giulia_platform_media_probe_opted_in(void)
{
    int debug_en = 0;
    int media_en = 0;
    (void)PE_parse_boot_argn("giulia_debug", &debug_en, sizeof(debug_en));
    (void)PE_parse_boot_argn("giulia_media_probe", &media_en, sizeof(media_en));
    return (debug_en == 1 && media_en == 1) ? 1 : 0;
}

static void giulia_rw_aperture_close(struct GiuliaRwAperture *slot)
{
    if (!slot) {
        return;
    }
    OSSafeReleaseNULL(slot->map);
    OSSafeReleaseNULL(slot->desc);
    slot->base = 0u;
    slot->bytes = 0u;
    slot->writable = 0u;
    slot->failed = 0u;
}

static int giulia_rw_aperture_open(struct GiuliaRwAperture *slot, uint64_t phys,
    uint32_t bytes, uint8_t writable)
{
    if (!slot || gmsp_validate_phys_span(phys, bytes) != GMSP_OK) {
        return -1;
    }
    if (slot->base) {
        if (slot->bytes < bytes) {
            return -1;
        }
        if (writable && !slot->writable) {
            return -1;
        }
        return 0;
    }
    if (slot->failed) {
        return -1;
    }
    IODirection dir = writable ? kIODirectionInOut : kIODirectionIn;
    IOOptionBits mapOpts = writable
        ? (IOOptionBits)kIOMapInhibitCache
        : (IOOptionBits)(kIOMapReadOnly | kIOMapInhibitCache);
    slot->desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)phys, (IOByteCount)bytes, dir);
    slot->map = slot->desc ? slot->desc->map(mapOpts) : NULL;
    if (!slot->map || slot->map->getVirtualAddress() == 0 ||
        slot->map->getLength() < (IOByteCount)bytes) {
        giulia_rw_aperture_close(slot);
        slot->failed = 1u;
        return -1;
    }
    slot->base = (uintptr_t)slot->map->getVirtualAddress();
    slot->bytes = bytes;
    slot->writable = writable;
    return 0;
}

static int giulia_media_rw_space_writable(unsigned space)
{
    return (space == GMSP_SPACE_GCC ||
            space == GMSP_SPACE_VIDEOCC ||
            space == GMSP_SPACE_CAMCC ||
            space == GMSP_SPACE_NFC_I2C) ? 1 : 0;
}

static int giulia_media_rw_write_allowed(unsigned space, uint32_t offset)
{
    if (gmsp_validate_mmio_access(space, offset) != GMSP_OK) {
        return 0;
    }
    if (space == GMSP_SPACE_GCC) {
        return (offset == GMSP_GCC_APCS_VOTE1 ||
                offset == GMSP_GCC_QUP1_S0_CMD_RCGR ||
                offset == GMSP_GCC_QUP1_S0_CFG_RCGR ||
                offset == GMSP_GCC_VIDEO_AHB_CBCR ||
                offset == GMSP_GCC_VIDEO_AXI0_CBCR ||
                offset == GMSP_GCC_VIDEO_XO_CBCR ||
                offset == GMSP_GCC_CAM_AHB_CBCR ||
                offset == GMSP_GCC_CAM_HF_AXI_CBCR ||
                offset == GMSP_GCC_CAM_SF_AXI_CBCR ||
                offset == GMSP_GCC_CAM_XO_CBCR) ? 1 : 0;
    }
    if (space == GMSP_SPACE_VIDEOCC) {
        return (offset == GMSP_VIDEOCC_MVS0_CMD_RCGR ||
                offset == GMSP_VIDEOCC_MVS0_CFG_RCGR ||
                offset == GMSP_VIDEOCC_MVS0C_GDSCR ||
                offset == GMSP_VIDEOCC_MVS0C_CBCR ||
                offset == GMSP_VIDEOCC_MVS0_GDSCR ||
                offset == GMSP_VIDEOCC_MVS0_CBCR ||
                offset == GMSP_VIDEOCC_AHB_CBCR ||
                offset == GMSP_VIDEOCC_XO_CBCR) ? 1 : 0;
    }
    if (space == GMSP_SPACE_CAMCC) {
        return (offset == GMSP_CAMCC_TITAN_TOP_GDSCR ||
                offset == GMSP_CAMCC_SLOW_AHB_CMD_RCGR ||
                offset == GMSP_CAMCC_SLOW_AHB_CFG_RCGR ||
                offset == GMSP_CAMCC_FAST_AHB_CMD_RCGR ||
                offset == GMSP_CAMCC_FAST_AHB_CFG_RCGR ||
                offset == GMSP_CAMCC_ICP_CMD_RCGR ||
                offset == GMSP_CAMCC_ICP_CFG_RCGR ||
                offset == GMSP_CAMCC_CCI0_CMD_RCGR ||
                offset == GMSP_CAMCC_CCI0_CFG_RCGR ||
                offset == GCCI_CAMCC_CCI1_CMD_RCGR ||
                offset == GCCI_CAMCC_CCI1_CFG_RCGR ||
                offset == GCCI_CAMCC_CCI2_CMD_RCGR ||
                offset == GCCI_CAMCC_CCI2_CFG_RCGR ||
                offset == GMSP_CAMCC_CPAS_AHB_CBCR ||
                offset == GMSP_CAMCC_CPAS_FAST_AHB_CBCR ||
                offset == GMSP_CAMCC_CAMNOC_RT_CMD_RCGR ||
                offset == GMSP_CAMCC_CAMNOC_RT_CFG_RCGR ||
                offset == GMSP_CAMCC_CAMNOC_RT_CBCR ||
                offset == GMSP_CAMCC_CAMNOC_NRT_CBCR ||
                offset == GMSP_CAMCC_CAMNOC_DCD_XO_CBCR ||
                offset == GMSP_CAMCC_CAMNOC_XO_CBCR ||
                offset == GMSP_CAMCC_QDSS_DEBUG_XO_CBCR ||
                offset == GMSP_CAMCC_GDSC_CBCR ||
                offset == GMSP_CAMCC_DRV_XO_CBCR ||
                offset == GMSP_CAMCC_DRV_AHB_CBCR ||
                offset == GMSP_CAMCC_CORE_AHB_CBCR ||
                offset == GMSP_CAMCC_ICP_AHB_CBCR ||
                offset == GMSP_CAMCC_ICP_CLK_CBCR ||
                offset == GMSP_CAMCC_CCI0_CBCR ||
                offset == GCCI_CAMCC_CCI1_CBCR ||
                offset == GCCI_CAMCC_CCI2_CBCR) ? 1 : 0;
    }
    if (space == GMSP_SPACE_NFC_I2C) {
        return (offset <= GMSP_NFC_I2C_BYTES - 4u) ? 1 : 0;
    }
    if (space == GMSP_SPACE_TLMM) {
        uint32_t gpio = offset / GMSP_TLMM_STRIDE;
        uint32_t pin_off = offset % GMSP_TLMM_STRIDE;
        if (gmsp_gpio_is_tz_reserved(gpio)) {
            return 0;
        }
        if (gpio != GMSP_NFC_GPIO_SDA && gpio != GMSP_NFC_GPIO_SCL &&
            gpio != GMSP_NFC_GPIO_VEN) {
            return 0;
        }
        return (pin_off == GMSP_TLMM_CFG_OFF || pin_off == GMSP_TLMM_IO_OFF) ? 1 : 0;
    }
    /* IRIS_VPU, QUP1_WRAP, CAM_CPAS, CAM_ICP, CAM_CCI0..2, QUP2_* are NEVER writable here! */
    return 0;
}

static int giulia_media_rw_resolve(struct GiuliaMediaRwCtx *ctx, unsigned space,
    uint32_t offset, uint8_t want_write, struct GiuliaRwAperture **slot_out,
    uint64_t *phys_out, uint32_t *map_bytes_out, uint32_t *reg_off_out, uint8_t *map_wr_out)
{
    if (!ctx || gmsp_validate_mmio_access(space, offset) != GMSP_OK) {
        return -1;
    }
    if (want_write && !giulia_media_rw_write_allowed(space, offset)) {
        return -1;
    }
    if (space == GMSP_SPACE_TLMM) {
        uint32_t gpio = offset / GMSP_TLMM_STRIDE;
        uint32_t pin_off = offset % GMSP_TLMM_STRIDE;
        int pin_idx = giulia_media_tlmm_slot(gpio);
        if (pin_idx < 0 || gmsp_gpio_is_tz_reserved(gpio) ||
            (pin_off != GMSP_TLMM_CFG_OFF && pin_off != GMSP_TLMM_IO_OFF)) {
            return -1;
        }
        *slot_out = &ctx->tlmm_pins[(unsigned)pin_idx];
        *phys_out = GMSP_TLMM_GPIO_PHYS + (uint64_t)gpio * (uint64_t)GMSP_TLMM_STRIDE;
        *map_bytes_out = GMSP_TLMM_STRIDE;
        *reg_off_out = pin_off;
        *map_wr_out = (uint8_t)((gpio == GMSP_NFC_GPIO_SDA || gpio == GMSP_NFC_GPIO_SCL ||
                                 gpio == GMSP_NFC_GPIO_VEN) ? 1u : 0u);
        return 0;
    }
    const struct gmsp_aperture_info *info = gmsp_aperture_desc(space);
    if (!info || space >= GMSP_SPACE_COUNT) {
        return -1;
    }
    *slot_out = &ctx->spaces[space];
    *phys_out = info->phys;
    *map_bytes_out = (space == GMSP_SPACE_GCC && info->bytes > GIULIA_MEDIA_GCC_MAP_BYTES)
        ? GIULIA_MEDIA_GCC_MAP_BYTES
        : info->bytes;
    *reg_off_out = offset;
    *map_wr_out = (uint8_t)giulia_media_rw_space_writable(space);
    if (*map_bytes_out < 4u || *reg_off_out > *map_bytes_out - 4u) {
        return -1;
    }
    return 0;
}

static int giulia_media_rw_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *value)
{
    struct GiuliaMediaRwCtx *ctx = (struct GiuliaMediaRwCtx *)cookie;
    struct GiuliaRwAperture *slot = NULL;
    uint64_t phys = 0u;
    uint32_t map_bytes = 0u;
    uint32_t reg_off = 0u;
    uint8_t map_wr = 0u;
    if (!value || giulia_media_rw_resolve(ctx, space, offset, 0u, &slot,
            &phys, &map_bytes, &reg_off, &map_wr) != 0) {
        return -1;
    }
    if (giulia_rw_aperture_open(slot, phys, map_bytes, map_wr) != 0) {
        return -1;
    }
#if defined(__aarch64__) && !defined(GMSP_HOST_TEST)
    *value = gmsp_aarch64_mmio_read32(slot->base, reg_off);
#else
    *value = *(const volatile uint32_t *)(slot->base + (uintptr_t)reg_off);
#endif
    return 0;
}

static int giulia_media_rw_write32(void *cookie, unsigned space, uint32_t offset, uint32_t value)
{
    struct GiuliaMediaRwCtx *ctx = (struct GiuliaMediaRwCtx *)cookie;
    struct GiuliaRwAperture *slot = NULL;
    uint64_t phys = 0u;
    uint32_t map_bytes = 0u;
    uint32_t reg_off = 0u;
    uint8_t map_wr = 0u;
    if (giulia_media_rw_resolve(ctx, space, offset, 1u, &slot,
            &phys, &map_bytes, &reg_off, &map_wr) != 0 || !map_wr) {
        return -1;
    }
    if (giulia_rw_aperture_open(slot, phys, map_bytes, 1u) != 0) {
        return -1;
    }
#if defined(__aarch64__) && !defined(GMSP_HOST_TEST)
    gmsp_aarch64_mmio_write32(slot->base, reg_off, value);
#else
    *(volatile uint32_t *)(slot->base + (uintptr_t)reg_off) = value;
#endif
    return 0;
}

static int giulia_media_rw_delay_us(void *cookie, uint32_t us)
{
    (void)cookie;
    if (us > GMSP_LIVE_XFER_MAX_US) {
        us = GMSP_LIVE_XFER_MAX_US;
    }
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
    if (us >= 1000u) {
        IOSleep(us / 1000u);
        if ((us % 1000u) != 0u) {
            IODelay(us % 1000u);
        }
    } else {
        IODelay(us);
    }
#endif
    return 0;
}

static void giulia_media_rw_ctx_release(struct GiuliaMediaRwCtx *ctx)
{
    if (!ctx) {
        return;
    }
    for (unsigned i = 0u; i < GMSP_SPACE_COUNT; i++) {
        giulia_rw_aperture_close(&ctx->spaces[i]);
    }
    for (unsigned i = 0u; i < GIULIA_MEDIA_TLMM_PIN_COUNT; i++) {
        giulia_rw_aperture_close(&ctx->tlmm_pins[i]);
    }
}

static void giulia_platform_nfc_probe_run(void)
{
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA NFC: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n");
        return;
    }
    struct GiuliaMediaRwCtx ctx;
    gmsp_zero(&ctx, sizeof(ctx));
    struct gmsp_nfc_probe_cfg cfg;
    gmsp_nfc_probe_default_cfg(&cfg);
    struct gmsp_nfc_probe_result res;
    gmsp_zero(&res, sizeof(res));

    const struct gmsp_live_io liveIo = {
        &ctx,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    (void)gmsp_nfc_live_probe(&liveIo, &cfg, &res);
    giulia_media_rw_ctx_release(&ctx);

    char line[512];
    if (giulia_media_nfc_format_probe(&res, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA NFC: probe_detail qup_ver=0x%x fw_rev=0x%x s0_cbcr=0x%x->0x%x vote1=0x%x->0x%x ios=0x%x/0x%x m_irq=0x%x fifo_d=%u aborts=%u ven_cfg=0x%x clkreq=%u vbat=%u try=%u ven_tog=%u\n",
        (unsigned)res.qup_hw_ver, (unsigned)res.se_fw_rev,
        (unsigned)res.s0_cbcr_before, (unsigned)res.s0_cbcr_after,
        (unsigned)res.vote1_before, (unsigned)res.vote1_after,
        (unsigned)res.se_ios_before, (unsigned)res.se_ios_after,
        (unsigned)res.last_m_irq, (unsigned)res.se_fifo_depth,
        (unsigned)res.aborts_issued,
        (unsigned)res.ven_cfg_before, (unsigned)res.clkreq_high,
        (unsigned)res.vbat_high, (unsigned)res.tx_attempts,
        (unsigned)res.ven_toggled);
}

static uint32_t platformVpuWorkerBusy;

static void giulia_platform_vpu_probe_run(void)
{
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA VPU: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n");
        return;
    }
    if (__atomic_load_n(&platformVpuWorkerBusy, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA VPU: probe busy=1 writes=0\n");
        return;
    }
    struct GiuliaMediaRwCtx ctx;
    gmsp_zero(&ctx, sizeof(ctx));
    struct gmsp_vpu_probe_cfg cfg;
    gmsp_vpu_probe_default_cfg(&cfg);
    struct gmsp_vpu_probe_result res;
    gmsp_zero(&res, sizeof(res));

    const struct gmsp_live_io liveIo = {
        &ctx,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    (void)gmsp_vpu_live_probe(&liveIo, &cfg, &res);
    giulia_media_rw_ctx_release(&ctx);

    char line[512];
    if (giulia_media_vpu_format_probe(&res, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA VPU: probe_detail vid_ahb=0x%x->0x%x pll0=0x%x pll1=0x%x vcc_ahb=0x%x vcc_xo=0x%x mvs0c=0x%x->0x%x cfg=0x%x cbcr=0x%x mvs0=0x%x/0x%x mvs1c=0x%x mvs1=0x%x aon_lpi=0x%x\n",
        (unsigned)res.vid_ahb_before, (unsigned)res.vid_ahb_after,
        (unsigned)res.pll0_mode, (unsigned)res.pll1_mode,
        (unsigned)res.vcc_ahb_cbcr, (unsigned)res.vcc_xo_cbcr,
        (unsigned)res.mvs0c_gdscr_before, (unsigned)res.mvs0c_gdscr_after,
        (unsigned)res.mvs0c_cfg_gdscr, (unsigned)res.mvs0c_cbcr,
        (unsigned)res.mvs0_gdscr, (unsigned)res.mvs0_cbcr,
        (unsigned)res.mvs1c_gdscr, (unsigned)res.mvs1_gdscr,
        (unsigned)res.iris_aon_lpi);
}

static uint32_t platformCamWorkerBusy;

/* ---- Wave 10D: Titan 880 Camera Probe (platform.cam.probe) ---- */
static void giulia_platform_cam_probe_run(void)
{
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA CAM: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n");
        return;
    }
    if (__atomic_load_n(&platformCamWorkerBusy, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA CAM: probe busy=1 writes=0\n");
        return;
    }
    struct GiuliaMediaRwCtx ctx;
    gmsp_zero(&ctx, sizeof(ctx));
    struct gmsp_cam_probe_cfg cfg;
    gmsp_cam_probe_default_cfg(&cfg);
    struct gmsp_cam_probe_result res;
    gmsp_zero(&res, sizeof(res));

    const struct gmsp_live_io liveIo = {
        &ctx,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    (void)gmsp_cam_live_probe(&liveIo, &cfg, &res);
    giulia_media_rw_ctx_release(&ctx);

    char line[512];
    if (giulia_media_cam_format_probe(&res, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA CAM: probe_detail cam_ahb=0x%x->0x%x pll0=0x%x titan=0x%x->0x%x bps=0x%x ipe0=0x%x ife0=0x%x cpas_cbcr=0x%x icp_cbcr=0x%x cci0_cbcr=0x%x caps=0x%x icp_fw=0x%x icp_irq=0x%x cci0_irq=0x%x\n",
        (unsigned)res.cam_ahb_before, (unsigned)res.cam_ahb_after,
        (unsigned)res.pll0_mode,
        (unsigned)res.titan_gdscr_before, (unsigned)res.titan_gdscr_after,
        (unsigned)res.bps_gdscr, (unsigned)res.ipe0_gdscr, (unsigned)res.ife0_gdscr,
        (unsigned)res.cpas_ahb_cbcr, (unsigned)res.icp_ahb_cbcr, (unsigned)res.cci0_cbcr,
        (unsigned)res.cpas_hw_caps, (unsigned)res.icp_fw_ver,
        (unsigned)res.icp_irq_status, (unsigned)res.cci0_irq_status0);
}

/* ---- Wave 10D: Iris VPU v3.3 Live PAS 9 + HFIv2 Bring-Up (platform.vpu.status / platform.vpu.start) ---- */
static struct givp_state platformVpuLastState;
static uint8_t platformVpuEverRan;

struct GiuliaVpuFwView {
    IOMemoryDescriptor *desc;
    IOMemoryMap *map;
    const uint8_t *pack;
    uint64_t phys;
    size_t bytes;
    uint8_t found;
    uint8_t valid_pack;
    uint8_t pin_matched;
};

static void giulia_vpu_fw_release(struct GiuliaVpuFwView *fw)
{
    if (!fw) {
        return;
    }
    OSSafeReleaseNULL(fw->map);
    OSSafeReleaseNULL(fw->desc);
    fw->pack = NULL;
    fw->phys = 0u;
    fw->bytes = 0u;
    fw->found = 0u;
    fw->valid_pack = 0u;
    fw->pin_matched = 0u;
}

static int giulia_vpu_fw_find_and_verify(struct GiuliaVpuFwView *fw,
    struct givp_mem_policy *policy_out)
{
    if (!fw) {
        return -1;
    }
    givp_memzero(fw, sizeof(*fw));
    if (policy_out) {
        givp_memzero(policy_out, sizeof(*policy_out));
    }
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
    if (policy_out) {
        policy_out->xnu_ram_base = (uint64_t)gPhysBase;
        policy_out->xnu_ram_bytes = (uint64_t)gPhysSize;
    }
    const struct mach_header_64 *h = &_mh_execute_header;
    if (h->magic != MH_MAGIC_64 || !h->ncmds || h->ncmds > 128u || h->sizeofcmds > 0x10000u) {
        return -1;
    }
    const uint8_t *p = (const uint8_t *)(h + 1);
    size_t left = (size_t)h->sizeofcmds;
    struct segment_command_64 found;
    givp_memzero(&found, sizeof(found));
    int have = 0;
    for (uint32_t i = 0u; i < h->ncmds; i++) {
        struct load_command c;
        if (left < sizeof(c)) {
            return -1;
        }
        memcpy(&c, p, sizeof(c));
        if (c.cmdsize < 8u || (c.cmdsize & 7u) != 0u || (size_t)c.cmdsize > left) {
            return -1;
        }
        if (c.cmd == LC_SEGMENT_64) {
            if (c.cmdsize < sizeof(found)) {
                return -1;
            }
            struct segment_command_64 s;
            memcpy(&s, p, sizeof(s));
            if (!strncmp(s.segname, "__VPU_FW", 16)) {
                if (have || c.cmdsize != sizeof(s) || s.nsects != 0u || s.flags != 0u ||
                    s.maxprot != 1 || s.initprot != 1) {
                    return -1;
                }
                found = s;
                have = 1;
            }
        }
        p += c.cmdsize;
        left -= (size_t)c.cmdsize;
    }
    if (left != 0u || !have || found.filesize < (uint64_t)GIVP_PACK_HEADER_BYTES ||
        found.filesize > (uint64_t)GIVP_MAX_PACK_BYTES ||
        (found.filesize & (uint64_t)(GIVP_PAGE_BYTES - 1u)) != 0u ||
        found.vmsize < found.filesize ||
        found.vmaddr < (uint64_t)gVirtBase ||
        found.vmaddr - (uint64_t)gVirtBase > (uint64_t)gPhysSize ||
        found.vmsize > (uint64_t)gPhysSize - (found.vmaddr - (uint64_t)gVirtBase) ||
        (uint64_t)gPhysBase > UINT64_MAX - (found.vmaddr - (uint64_t)gVirtBase)) {
        return -1;
    }
    fw->found = 1u;
    fw->phys = (uint64_t)gPhysBase + (found.vmaddr - (uint64_t)gVirtBase);
    fw->bytes = (size_t)found.filesize;
    fw->desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)fw->phys, (IOByteCount)fw->bytes, kIODirectionIn);
    fw->map = fw->desc ? fw->desc->map(kIOMapReadOnly | kIOMapCopybackCache) : NULL;
    if (!fw->map || fw->map->getVirtualAddress() == 0 ||
        fw->map->getLength() < (IOByteCount)fw->bytes) {
        giulia_vpu_fw_release(fw);
        return -1;
    }
    fw->pack = (const uint8_t *)(uintptr_t)fw->map->getVirtualAddress();

    struct givp_pack_plan *plan = (struct givp_pack_plan *)IOMalloc(sizeof(*plan));
    if (!plan) {
        giulia_vpu_fw_release(fw);
        return -1;
    }
    uint32_t ov_idx = 0u;
    int vrc = givp_validate_pack(fw->pack, fw->bytes, NULL, policy_out, plan, &ov_idx);
    IOFree(plan, sizeof(*plan));
    if (vrc != GIVP_OK) {
        giulia_vpu_fw_release(fw);
        return -1;
    }
    fw->valid_pack = 1u;
    unsigned char digest[32];
    gwh_sha256(fw->pack, fw->bytes, digest);
    if (fw->bytes == (size_t)GIVP_STOCK_PACK_BYTES &&
        gwh_equal(digest, givp_stock_pack_sha256)) {
        fw->pin_matched = 1u;
    }
    return 0;
#else
    return -1;
#endif
}

static void giulia_platform_vpu_status_run(void)
{
    if (__atomic_load_n(&platformVpuWorkerBusy, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA VPU: status busy=1 writes=0\n");
        return;
    }
    struct GiuliaVpuFwView fw;
    struct givp_mem_policy pol;
    (void)giulia_vpu_fw_find_and_verify(&fw, &pol);

    char line[512];
    if (giulia_iris_vpu_format_status(&platformVpuLastState, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA VPU: status ran=%u fw_seg=%u pack_ok=%u pin_ok=%u fw_bytes=%u pin_bytes=%u writes=0\n",
        (unsigned)platformVpuEverRan,
        (unsigned)fw.found, (unsigned)fw.valid_pack, (unsigned)fw.pin_matched,
        (unsigned)fw.bytes, (unsigned)GIVP_STOCK_PACK_BYTES);
    giulia_vpu_fw_release(&fw);
}

#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
struct GiuliaVpuLiveCtx {
    struct GiuliaMediaRwCtx rw;
    struct gmsp_vpu_power_lease pwr;
    struct GiuliaRwAperture iris_rw;
    struct GiuliaRwAperture smmu_rw;
    struct givp_smmu_state smmu;
    IOBufferMemoryDescriptor *mdt_mem;
    IOBufferMemoryDescriptor *hfi_mem;
    IOBufferMemoryDescriptor *sfr_mem;
    IOBufferMemoryDescriptor *dec_bs_mem;
    IOBufferMemoryDescriptor *dec_persist_mem;
    IOBufferMemoryDescriptor *dec_comv_mem;
    IOBufferMemoryDescriptor *dec_non_comv_mem;
    IOBufferMemoryDescriptor *dec_line_mem;
    IOBufferMemoryDescriptor *dec_bin_mem;
    IOBufferMemoryDescriptor *dec_dpb_mem[GIVP_HFI_DEC_DPB_POOL_MAX];
    IOBufferMemoryDescriptor *dec_raw_mem[GIVP_HFI_DEC_RAW_POOL_MAX];
    IOBufferMemoryDescriptor *smmu_tbl_mem;
    struct givp_smmu_region *smmu_extra;
    uint32_t smmu_extra_count;
    uint32_t smmu_tbl_bytes;
    uint64_t last_mdt_pa;
    uint8_t vpu_active;
};

static int giulia_vpu_alloc_dec_buf(IOBufferMemoryDescriptor **out_mem,
    uint8_t **out_va,
    uint32_t bytes,
    uint32_t iova,
    const uint8_t *init_data,
    uint32_t init_bytes,
    struct givp_smmu_region *extra,
    uint32_t extra_cap,
    uint32_t *extra_count)
{
    if (!out_mem || !out_va || bytes == 0u || (bytes & 0xfffu) != 0u
        || !extra || !extra_count || init_bytes > bytes) {
        return -1;
    }
    *out_mem = NULL;
    *out_va = NULL;

    IOBufferMemoryDescriptor *mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        (size_t)bytes, 0x4000u);
    if (!mem) {
        mem = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task,
            kIODirectionInOut | kIOMemoryMapperNone | kIOMapWriteCombineCache,
            (size_t)bytes, 0x1000u);
    }
    if (!mem) {
        return -1;
    }
    uint8_t *va = (uint8_t *)mem->getBytesNoCopy();
    if (!va) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    givp_dma_memzero(va, (size_t)bytes);
    if (init_data && init_bytes > 0u) {
        givp_dma_memcpy_to(va, init_data, (size_t)init_bytes);
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    givp_aarch64_cache_clean_va(va, (size_t)bytes);
#endif

    uint32_t off = 0u;
    while (off < bytes) {
        IOByteCount segLen = 0u;
        uint64_t segPa = (uint64_t)mem->getPhysicalSegment(
            (IOByteCount)off, &segLen, kIOMemoryMapperNone);
        uint32_t rem = bytes - off;
        uint32_t chunk = (segLen > (IOByteCount)rem) ? rem : (uint32_t)segLen;
        chunk &= ~UINT32_C(0xfff);
        if (segPa == 0u || (segPa & UINT64_C(0xfff)) != 0u || chunk == 0u
            || segPa > GIVP_SMMU_PA_LIMIT - (uint64_t)chunk) {
            OSSafeReleaseNULL(mem);
            return -1;
        }
        uint32_t curIova = iova + off;
        if (*extra_count > 0u) {
            struct givp_smmu_region *prev = &extra[*extra_count - 1u];
            if (prev->pa + (uint64_t)prev->bytes == segPa
                && prev->iova + prev->bytes == curIova
                && prev->bytes <= UINT32_C(0x10000000) - chunk) {
                prev->bytes += chunk;
                off += chunk;
                continue;
            }
        }
        if (*extra_count >= extra_cap) {
            OSSafeReleaseNULL(mem);
            return -1;
        }
        extra[*extra_count].pa = segPa;
        extra[*extra_count].iova = curIova;
        extra[*extra_count].bytes = chunk;
        ++(*extra_count);
        off += chunk;
    }

    *out_mem = mem;
    *out_va = va;
    return 0;
}

static int giulia_vpu_live_authorize(void *cookie, uint32_t op_tag)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    (void)op_tag;
    return (c && c->pwr.active) ? 1 : 0;
}

static int giulia_vpu_live_scm_call(void *cookie, struct ggs_regs *regs)
{
    (void)cookie;
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
    return gspp_aarch64_smc_call(NULL, regs);
#else
    (void)regs;
    return -1;
#endif
}

static int giulia_vpu_live_delay_us(void *cookie, uint32_t us)
{
    return giulia_media_rw_delay_us(cookie, us);
}

static int giulia_vpu_live_mdt_alloc(void *cookie, const uint8_t *mdt, size_t mdt_bytes,
    uint64_t *out_pa)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (!c || !mdt || !mdt_bytes || !out_pa || c->mdt_mem) {
        return -1;
    }
    size_t allocBytes = (mdt_bytes + 0x3fffu) & ~(size_t)0x3fffu;
    if (!allocBytes || allocBytes > 0x100000u) {
        return -1;
    }
    IOBufferMemoryDescriptor *mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        allocBytes, 0x4000u);
    if (!mem) {
        return -1;
    }
    IOByteCount span = 0u;
    uint64_t pa = (uint64_t)mem->getPhysicalSegment(0u, &span, kIOMemoryMapperNone);
    uint8_t *cpu = (uint8_t *)mem->getBytesNoCopy();
    if (!cpu || span < (IOByteCount)allocBytes || (pa & 0x3fffULL) != 0ULL ||
        pa >= GIVP_MAX_DMA_PA_LIMIT || allocBytes > GIVP_MAX_DMA_PA_LIMIT - pa) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    volatile uint8_t *dst = (volatile uint8_t *)cpu;
    for (size_t i = 0u; i < mdt_bytes; i++) {
        dst[i] = mdt[i];
    }
    for (size_t i = mdt_bytes; i < allocBytes; i++) {
        dst[i] = 0u;
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    givp_aarch64_cache_clean_va(cpu, allocBytes);
#endif
    c->mdt_mem = mem;
    c->last_mdt_pa = pa;
    *out_pa = pa;
    return 0;
}

static void giulia_vpu_live_mdt_free(void *cookie)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (c) {
        OSSafeReleaseNULL(c->mdt_mem);
    }
}

static int giulia_vpu_live_wc_write_chunk(void *cookie, uint64_t phys_addr,
    const uint8_t *src, size_t bytes)
{
    (void)cookie;
    if (!bytes || bytes > (size_t)GIVP_MAX_COPY_CHUNK_BYTES ||
        phys_addr < GIVP_CARVEOUT_PHYS ||
        phys_addr - GIVP_CARVEOUT_PHYS > (uint64_t)GIVP_CARVEOUT_BYTES ||
        bytes > (size_t)((uint64_t)GIVP_CARVEOUT_BYTES - (phys_addr - GIVP_CARVEOUT_PHYS))) {
        return -1;
    }
    uint64_t mapPa = phys_addr & ~UINT64_C(0xfff);
    size_t lead = (size_t)(phys_addr - mapPa);
    size_t mapBytes = (lead + bytes + 0xfffu) & ~(size_t)0xfffu;
    if (mapPa < GIVP_CARVEOUT_PHYS ||
        mapBytes > (size_t)((uint64_t)GIVP_CARVEOUT_BYTES - (mapPa - GIVP_CARVEOUT_PHYS))) {
        return -1;
    }
    IOMemoryDescriptor *desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)mapPa, (IOByteCount)mapBytes, kIODirectionInOut);
    IOMemoryMap *map = desc ? desc->map(kIOMapWriteCombineCache) : NULL;
    if (!map || map->getVirtualAddress() == 0 || map->getLength() < (IOByteCount)mapBytes) {
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(desc);
        return -1;
    }
    uint8_t *base = (uint8_t *)(uintptr_t)map->getVirtualAddress();
    volatile uint8_t *dst = (volatile uint8_t *)(base + lead);
    if (src) {
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = src[i];
        }
    } else {
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = 0u;
        }
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    givp_aarch64_cache_clean_va(base, mapBytes);
#endif
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(desc);
    return 0;
}

static int giulia_vpu_live_cache_clean(void *cookie, uint64_t phys_addr,
    const void *va, size_t bytes)
{
    (void)cookie;
    (void)phys_addr;
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    if (va && bytes > 0u) {
        givp_aarch64_cache_clean_va(va, bytes);
    } else {
        __asm__ volatile("dsb sy" ::: "memory");
    }
#else
    (void)va;
    (void)bytes;
#endif
    return 0;
}

static uint32_t giulia_vpu_live_mmio_read32(void *cookie, uint32_t offset)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (!c || !c->iris_rw.base || (offset & 3u) != 0u ||
        c->iris_rw.bytes < 4u || offset > c->iris_rw.bytes - 4u) {
        return 0xffffffffu;
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    return givp_aarch64_mmio_read32(c->iris_rw.base, offset);
#else
    return *(const volatile uint32_t *)(c->iris_rw.base + (uintptr_t)offset);
#endif
}

static void giulia_vpu_live_mmio_write32(void *cookie, uint32_t offset, uint32_t value)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (!c || !c->iris_rw.base || !c->iris_rw.writable || (offset & 3u) != 0u ||
        c->iris_rw.bytes < 4u || offset > c->iris_rw.bytes - 4u) {
        return;
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    givp_aarch64_mmio_write32(c->iris_rw.base, offset, value);
#else
    *(volatile uint32_t *)(c->iris_rw.base + (uintptr_t)offset) = value;
#endif
}

static uint32_t giulia_vpu_live_smmu_read32(void *cookie, uint32_t offset)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (!c || !c->smmu_rw.base || (offset & 3u) != 0u ||
        c->smmu_rw.bytes < 4u || offset > c->smmu_rw.bytes - 4u) {
        return 0xffffffffu;
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    return givp_aarch64_mmio_read32(c->smmu_rw.base, offset);
#else
    return *(const volatile uint32_t *)(c->smmu_rw.base + (uintptr_t)offset);
#endif
}

static void giulia_vpu_live_smmu_write32(void *cookie, uint32_t offset, uint32_t value)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    if (!c || !c->smmu_rw.base || !c->smmu_rw.writable || (offset & 3u) != 0u ||
        c->smmu_rw.bytes < 4u || offset > c->smmu_rw.bytes - 4u) {
        return;
    }
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    givp_aarch64_mmio_write32(c->smmu_rw.base, offset, value);
#else
    *(volatile uint32_t *)(c->smmu_rw.base + (uintptr_t)offset) = value;
#endif
}

static int giulia_vpu_live_smmu_quiescent(void *cookie)
{
    struct GiuliaVpuLiveCtx *c = (struct GiuliaVpuLiveCtx *)cookie;
    return (c && !c->vpu_active) ? 1 : 0;
}

static int giulia_vpu_live_smmu_clean(void *cookie, const void *va, size_t bytes)
{
    return giulia_vpu_live_cache_clean(cookie, 0u, va, bytes);
}
#endif

#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
static void giulia_vpu_session_log_cb(void *cookie, const char *line)
{
    (void)cookie;
    if (line && line[0]) {
        IOLog("GIULIA VPU: %s\n", line);
        IOSleep(15);
    }
}

static void giulia_platform_vpu_run_impl(unsigned full_hfi)
{
    const int isDec = (full_hfi == 3u || full_hfi == 4u) ? 1 : 0;
    const int isHevc = (full_hfi == 4u) ? 1 : 0;
    const char *mode = isHevc ? "hevc_decode"
        : ((full_hfi == 3u) ? "h264_decode"
            : ((full_hfi == 2u) ? "h264" : (full_hfi ? "start" : "pas")));
    struct GiuliaVpuFwView fw;
    struct givp_mem_policy pol;
    if (giulia_vpu_fw_find_and_verify(&fw, &pol) != 0 || !fw.valid_pack || !fw.pin_matched) {
        IOLog("GIULIA VPU: %s rejected fw_seg=%u pack_ok=%u pin_ok=%u bytes=%u writes=0\n",
            mode, (unsigned)fw.found, (unsigned)fw.valid_pack, (unsigned)fw.pin_matched,
            (unsigned)fw.bytes);
        giulia_vpu_fw_release(&fw);
        return;
    }

    struct GiuliaVpuLiveCtx *ctx = (struct GiuliaVpuLiveCtx *)IOMalloc(sizeof(*ctx));
    if (!ctx) {
        IOLog("GIULIA VPU: %s failed=nomem writes=0\n", mode);
        giulia_vpu_fw_release(&fw);
        return;
    }
    givp_memzero(ctx, sizeof(*ctx));
    givp_memzero(&platformVpuLastState, sizeof(platformVpuLastState));
    platformVpuEverRan = 1u;

    const struct gmsp_live_io pwrIo = {
        &ctx->rw,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    IOLog("GIULIA VPU: step=pwr_mvs0c mode=%s\n", mode);
    IOSleep(40);
    int pwrRc = gmsp_vpu_power_acquire(&pwrIo, &ctx->pwr);
    if (pwrRc != GMSP_OK) {
        platformVpuLastState.phase = GIVP_PHASE_FAILED;
        platformVpuLastState.result = GIVP_ERR_PREREQ;
        platformVpuLastState.backend_rc = pwrRc;
        IOLog("GIULIA VPU: %s mvs0c_power_rc=%d restored=%u\n",
            mode, pwrRc, (unsigned)(ctx->pwr.restore_failed ? 0u : 1u));
        giulia_media_rw_ctx_release(&ctx->rw);
        IOFree(ctx, sizeof(*ctx));
        giulia_vpu_fw_release(&fw);
        return;
    }
    IOLog("GIULIA VPU: step=pwr_mvs0c_ok mvs0_ro=0x%x/0x%x xo8124=0x%x\n",
        (unsigned)ctx->pwr.ro_mvs0_gdscr, (unsigned)ctx->pwr.ro_mvs0_cbcr,
        (unsigned)ctx->pwr.ro_xo_clk_cbcr);
    IOSleep(40);

    /* For full HFI bring-up (platform.vpu.start), power ON MVS0 (vcodec core
     * GDSC 0x80a4 + MVS0_CBCR 0x80b8) BEFORE PAS_AUTH_AND_RESET & QCOM_SCM_MP_VIDEO_VAR
     * (0x42000c08), matching both mainline iris_core.c & OnePlus msm_vidc_iris33.c.
     * platform.vpu.pas intentionally stays strictly MVS0C-only (Wave 11 safe path). */
    int mvs0Rc = GMSP_OK;
    unsigned mvs0Acquired = 0u;
    if (full_hfi) {
        IOLog("GIULIA VPU: step=pwr_mvs0\n");
        IOSleep(40);
        mvs0Rc = gmsp_vpu_mvs0_acquire(&pwrIo, &ctx->pwr);
        if (mvs0Rc != GMSP_OK) {
            platformVpuLastState.phase = GIVP_PHASE_FAILED;
            platformVpuLastState.result = GIVP_ERR_PREREQ;
            platformVpuLastState.backend_rc = mvs0Rc;
            IOLog("GIULIA VPU: step=pwr_mvs0_fail rc=%d gdscr=0x%x cbcr=0x%x\n",
                mvs0Rc, (unsigned)ctx->pwr.mvs0_gdscr_on, (unsigned)ctx->pwr.mvs0_cbcr_on);
            IOSleep(40);
            gmsp_vpu_power_release(&pwrIo, &ctx->pwr);
            giulia_media_rw_ctx_release(&ctx->rw);
            IOFree(ctx, sizeof(*ctx));
            giulia_vpu_fw_release(&fw);
            return;
        }
        mvs0Acquired = 1u;
        IOLog("GIULIA VPU: step=pwr_mvs0_ok gdscr=0x%x cbcr=0x%x\n",
            (unsigned)ctx->pwr.mvs0_gdscr_on, (unsigned)ctx->pwr.mvs0_cbcr_on);
        IOSleep(40);
    }

    if (giulia_rw_aperture_open(&ctx->iris_rw, GIVP_IRIS_MMIO_PHYS, GIVP_IRIS_MMIO_BYTES, 1u) != 0) {
        platformVpuLastState.phase = GIVP_PHASE_FAILED;
        platformVpuLastState.result = GIVP_ERR_PREREQ;
        if (mvs0Acquired) {
            gmsp_vpu_mvs0_release(&pwrIo, &ctx->pwr);
        }
        gmsp_vpu_power_release(&pwrIo, &ctx->pwr);
        giulia_media_rw_ctx_release(&ctx->rw);
        IOFree(ctx, sizeof(*ctx));
        giulia_vpu_fw_release(&fw);
        IOLog("GIULIA VPU: %s failed=iris-mmio-map restored=1\n", mode);
        return;
    }

    const struct givp_ops vpuOps = {
        ctx,
        giulia_vpu_live_authorize,
        NULL,
        NULL,
        giulia_vpu_live_scm_call,
        giulia_vpu_live_delay_us,
        giulia_vpu_live_mdt_alloc,
        giulia_vpu_live_mdt_free,
        giulia_vpu_live_wc_write_chunk,
        giulia_vpu_live_cache_clean,
        giulia_vpu_live_mmio_read32,
        giulia_vpu_live_mmio_write32
    };

    if (mvs0Acquired) {
        uint32_t clkPre = giulia_vpu_live_mmio_read32(ctx, GIVP_REG_WRAPPER_CORE_CLK_CFG);
        /* Apply full SM8650 Iris v3.3 preset table (0xB0088 mask 0x11, NoC QoS
         * 0x13030..0x13448, 0xA013C=0x99) before PAS_AUTH_AND_RESET, matching
         * OnePlusOSS msm_vidc_iris33.c:945 (__set_registers). */
        givp_iris33_apply_presets(&vpuOps);
        uint32_t clkPost = giulia_vpu_live_mmio_read32(ctx, GIVP_REG_WRAPPER_CORE_CLK_CFG);
        uint32_t presetRb = giulia_vpu_live_mmio_read32(ctx, GIVP_REG_CPU_CS_PRESET_A013C);
        IOLog("GIULIA VPU: step=core_clk pre=0x%x post=0x%x preset=0x%x\n",
            (unsigned)clkPre, (unsigned)clkPost, (unsigned)presetRb);
        IOSleep(40);
    }

    /* Allocate 16 KiB-aligned WriteCombine HFI QTBL+queues + SFR + InhibitCache 3-level LPAE tables. */
    const uint32_t qBytes = 16384u;
    const size_t slabBytes = (size_t)givp_hfi_total_slab_bytes(qBytes);
    const size_t slabAlloc = (slabBytes + 0x3fffu) & ~(size_t)0x3fffu;
    ctx->hfi_mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        slabAlloc, 0x4000u);
    ctx->sfr_mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        0x4000u, 0x4000u);
    const size_t smmuTblBytes = isDec
        ? (size_t)GIVP_SMMU_DEC_TABLES_BYTES : (size_t)GIVP_SMMU_TABLES_BYTES;
    ctx->smmu_tbl_bytes = (uint32_t)smmuTblBytes;
    ctx->smmu_tbl_mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapInhibitCache,
        smmuTblBytes, 0x4000u);

    uint8_t *decRawVa[GIVP_HFI_DEC_RAW_POOL_MAX];
    uint32_t decDpbCount = 0u;
    uint32_t decRawCount = 0u;
    int decBufsOk = 0;
    givp_memzero(decRawVa, sizeof(decRawVa));
    if (isDec) {
        const size_t extraBytes = (size_t)GIVP_HFI_DEC_SMMU_EXTRA_MAX
            * sizeof(struct givp_smmu_region);
        ctx->smmu_extra = (struct givp_smmu_region *)IOMalloc(extraBytes);
        if (ctx->smmu_extra) {
            givp_memzero(ctx->smmu_extra, extraBytes);
            uint8_t *tmpVa = NULL;
            const uint32_t dpbStride = givp_hfi_dpb_qc08c_bytes(320u, 240u);
            const uint32_t rawStride = givp_hfi_raw_nv12_bytes(320u, 240u);
            const uint8_t *bsData = isHevc ? givp_hfi_dec_hevc_idr_320x240 : givp_hfi_dec_h264_idr_320x240;
            const uint32_t bsBytes = isHevc ? GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES : GIVP_HFI_DEC_H264_IDR_320X240_BYTES;
            const uint32_t comvPages = isHevc ? UINT32_C(0x00180000) : GIVP_SMMU_HFI_DEC_COMV_PAGES;
            const uint32_t nonComvIova = isHevc ? UINT32_C(0x27000000) : GIVP_SMMU_HFI_DEC_NONCOMV_IOVA;
            const uint32_t nonComvPages = isHevc ? UINT32_C(0x00180000) : GIVP_SMMU_HFI_DEC_NONCOMV_PAGES;
            int aRc = 0;
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_bs_mem, &tmpVa, GIVP_HFI_DEC_BITSTREAM_BYTES,
                GIVP_SMMU_HFI_DEC_BS_IOVA,
                bsData, bsBytes,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_persist_mem, &tmpVa, GIVP_HFI_H264_PERSIST_PAGES,
                GIVP_SMMU_HFI_DEC_PERSIST_IOVA, NULL, 0u,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_comv_mem, &tmpVa, comvPages,
                GIVP_SMMU_HFI_DEC_COMV_IOVA, NULL, 0u,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_non_comv_mem, &tmpVa, nonComvPages,
                nonComvIova, NULL, 0u,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_line_mem, &tmpVa, GIVP_SMMU_HFI_DEC_LINE_PAGES,
                GIVP_SMMU_HFI_DEC_LINE_IOVA, NULL, 0u,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            aRc |= giulia_vpu_alloc_dec_buf(
                &ctx->dec_bin_mem, &tmpVa, GIVP_SMMU_HFI_DEC_BIN_PAGES,
                GIVP_SMMU_HFI_DEC_BIN_IOVA, NULL, 0u,
                ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX, &ctx->smmu_extra_count);
            if (aRc == 0) {
                uint32_t bi;
                for (bi = 0u; bi < GIVP_HFI_DEC_DPB_POOL_MAX; ++bi) {
                    if (giulia_vpu_alloc_dec_buf(
                            &ctx->dec_dpb_mem[bi], &tmpVa, dpbStride,
                            GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA + bi * GIVP_SMMU_HFI_DEC_DPB_STRIDE,
                            NULL, 0u, ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX,
                            &ctx->smmu_extra_count) != 0) {
                        break;
                    }
                    ++decDpbCount;
                }
                for (bi = 0u; bi < GIVP_HFI_DEC_RAW_POOL_MAX; ++bi) {
                    if (giulia_vpu_alloc_dec_buf(
                            &ctx->dec_raw_mem[bi], &decRawVa[bi], rawStride,
                            GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA + bi * GIVP_SMMU_HFI_DEC_RAW_STRIDE,
                            NULL, 0u, ctx->smmu_extra, GIVP_HFI_DEC_SMMU_EXTRA_MAX,
                            &ctx->smmu_extra_count) != 0) {
                        break;
                    }
                    ++decRawCount;
                }
                decBufsOk = (decDpbCount >= GIVP_HFI_DEC_DEFAULT_MIN_OUT
                             && decRawCount >= GIVP_HFI_DEC_DEFAULT_MIN_OUT) ? 1 : 0;
            }
            IOLog("GIULIA VPU: step=dec_alloc ok=%d segs=%u dpb=%u raw=%u\n",
                decBufsOk, (unsigned)ctx->smmu_extra_count,
                (unsigned)decDpbCount, (unsigned)decRawCount);
            IOSleep(20);
        }
    }

    uint64_t hfiPa = 0u, sfrPa = 0u, tblPa = 0u;
    uint8_t *hfiVa = NULL;
    uint8_t *sfrVa = NULL;
    uint64_t *tblVa = NULL;
    if (ctx->hfi_mem) {
        IOByteCount hfiSpan = 0u;
        hfiPa = (uint64_t)ctx->hfi_mem->getPhysicalSegment(0u, &hfiSpan, kIOMemoryMapperNone);
        hfiVa = (hfiSpan >= (IOByteCount)slabAlloc) ? (uint8_t *)ctx->hfi_mem->getBytesNoCopy() : NULL;
    }
    if (ctx->sfr_mem) {
        IOByteCount sfrSpan = 0u;
        sfrPa = (uint64_t)ctx->sfr_mem->getPhysicalSegment(0u, &sfrSpan, kIOMemoryMapperNone);
        sfrVa = (sfrSpan >= (IOByteCount)(GIVP_HFI_SFR_BYTES + GIVP_HFI_MMAP_BYTES))
            ? (uint8_t *)ctx->sfr_mem->getBytesNoCopy() : NULL;
    }
    if (ctx->smmu_tbl_mem) {
        IOByteCount tblSpan = 0u;
        tblPa = (uint64_t)ctx->smmu_tbl_mem->getPhysicalSegment(0u, &tblSpan, kIOMemoryMapperNone);
        tblVa = (tblSpan >= (IOByteCount)smmuTblBytes)
            ? (uint64_t *)ctx->smmu_tbl_mem->getBytesNoCopy() : NULL;
    }

    const struct givp_smmu_io smmuIo = {
        ctx,
        giulia_vpu_live_smmu_read32,
        giulia_vpu_live_smmu_write32,
        giulia_vpu_live_delay_us,
        giulia_vpu_live_smmu_quiescent,
        giulia_vpu_live_smmu_clean
    };

    struct givp_hfi_ring ring;
    givp_memzero(&ring, sizeof(ring));
    int smmuRc = GIVP_SMMU_ERR_ARG;
    int smmuOk = 0;
    IOLog("GIULIA VPU: step=smmu\n");
    IOSleep(40);
    if (hfiVa && sfrVa && tblVa && hfiPa != 0u && sfrPa != 0u && tblPa != 0u &&
        giulia_rw_aperture_open(&ctx->smmu_rw, GIVP_APPS_SMMU_PHYS, GIVP_APPS_SMMU_BYTES, 1u) == 0) {
        struct givp_smmu_map_spec smmuSpec;
        givp_memzero(&smmuSpec, sizeof(smmuSpec));
        smmuSpec.table_pa   = tblPa;
        smmuSpec.qtbl_pa    = hfiPa;
        smmuSpec.sfr_pa     = sfrPa;
        smmuSpec.qtbl_iova  = GIVP_SMMU_HFI_QTBL_IOVA;
        smmuSpec.qtbl_bytes = (uint32_t)slabAlloc;
        smmuSpec.sfr_iova   = GIVP_SMMU_HFI_SFR_IOVA;
        /* Map 4 KiB SFR (0x25820000) + 4 KiB v1 MMAP_BUF (0x25821000), matching
         * OnePlusOSS msm_vidc_iris33.c:239-243 & venus_hfi_queue.c:656-704. */
        smmuSpec.sfr_bytes  = GIVP_HFI_SFR_BYTES + GIVP_HFI_MMAP_BYTES;
        smmuSpec.tables_bytes = ctx->smmu_tbl_bytes;
        if (isDec && decBufsOk && ctx->smmu_extra && ctx->smmu_extra_count > 0u) {
            smmuSpec.extra_regions = ctx->smmu_extra;
            smmuSpec.extra_region_count = ctx->smmu_extra_count;
        }
        smmuSpec.sid             = GIVP_SMMU_NONSEC_SID;
        smmuSpec.extra_sids[0]   = GIVP_SMMU_NONSEC_PIXEL_SID; /* 0x1947 non_secure_pixel_cb */
        smmuSpec.extra_sid_count = 1u;
        smmuSpec.use_wb_pte      = 0u; /* Normal-NC matches kIOMapWriteCombineCache */
        smmuRc = givp_smmu_attach(&smmuIo, &smmuSpec, tblVa, &ctx->smmu);
        if (smmuRc == GIVP_SMMU_OK) {
            ring.qtbl_va     = hfiVa;
            ring.sfr_va      = sfrVa;
            ring.mmap_va     = sfrVa + GIVP_HFI_SFR_BYTES;
            ring.qtbl_phys   = hfiPa;
            ring.sfr_phys    = sfrPa;
            ring.mmap_phys   = sfrPa + GIVP_HFI_SFR_BYTES;
            ring.qtbl_iova   = GIVP_SMMU_HFI_QTBL_IOVA;
            ring.sfr_iova    = GIVP_SMMU_HFI_SFR_IOVA;
            ring.mmap_iova   = GIVP_SMMU_HFI_MMAP_IOVA;
            ring.queue_bytes = qBytes;
            smmuOk = 1;
        }
    }
    IOLog("GIULIA VPU: step=smmu_done ok=%d rc=%d cb=%u slot=%u esids=%u\n",
        smmuOk, smmuRc, (unsigned)ctx->smmu.cb, (unsigned)ctx->smmu.slot,
        (unsigned)ctx->smmu.extra_sid_attached);
    IOSleep(40);

    /* Phase 1: Always execute PAS 9 cold-boot & TrustZone authentication, even if
     * apps_smmu attach is unavailable, so live silicon independently verifies PAS 9. */
    int bootRc = GIVP_ERR_STATE;
    int cpRc = -1;
    int hfiRc = -1;
    int imgRc = -1;
    int pcRc = -1;
    int sdRc = -1;
    int lpiRc = -1;
    int ctrlLpiRc = -1;
    uint32_t lpiStat = 0u;
    uint32_t cpuLpiStat = 0u;
    uint32_t dbgLpiStat = 0u;
    uint32_t clkCfgRo = 0u;
    uint32_t hfiPeakReady = 0u, hfiPeakInit = 0u, hfiPeakPc = 0u;
    struct givp_boot_diag bootDiag;
    givp_memzero(&bootDiag, sizeof(bootDiag));
    char sfrMsg[49];
    givp_memzero(sfrMsg, sizeof(sfrMsg));
    sfrMsg[0] = '-';

    IOLog("GIULIA VPU: step=pas9_boot\n");
    IOSleep(40);
    ctx->vpu_active = 1u;
    bootRc = givp_pas_boot(&vpuOps, &platformVpuLastState,
        fw.pack, fw.bytes, givp_stock_pack_sha256, &pol);
    if (bootRc == GIVP_OK) {
        platformVpuLastState.wrapper_hw_version =
            giulia_vpu_live_mmio_read32(ctx, GIVP_REG_WRAPPER_HW_VERSION);
        platformVpuLastState.ctrl_status =
            giulia_vpu_live_mmio_read32(ctx, GIVP_REG_CTRL_STATUS);
        platformVpuLastState.tz_cpu_status =
            giulia_vpu_live_mmio_read32(ctx, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
        clkCfgRo = giulia_vpu_live_mmio_read32(ctx, GIVP_REG_WRAPPER_CORE_CLK_CFG);
        IOLog("GIULIA VPU: step=pas9_ok hw=0x%x ctrl=0x%x tz=0x%x clkcfg=0x%x\n",
            (unsigned)platformVpuLastState.wrapper_hw_version,
            (unsigned)platformVpuLastState.ctrl_status,
            (unsigned)platformVpuLastState.tz_cpu_status,
            (unsigned)clkCfgRo);
        IOSleep(40);

        /* Always run strictly read-only INFO_IS_CALL_AVAIL(0x02000c08) probe. */
        IOLog("GIULIA VPU: step=cp_probe\n");
        IOSleep(40);
        int cpAvailRc = givp_scm_probe_video_var(&vpuOps, &platformVpuLastState);
        IOLog("GIULIA VPU: step=cp_probe_done avail=%u rc=%d\n",
            (unsigned)platformVpuLastState.cp_avail, cpAvailRc);
        IOSleep(40);

        if (full_hfi) {
            if (platformVpuLastState.cp_avail) {
                IOLog("GIULIA VPU: step=cp_video_var\n");
                IOSleep(40);
                cpRc = givp_scm_mem_protect_video_var(&vpuOps, &platformVpuLastState,
                    GIVP_CP_START_SM8650, GIVP_CP_SIZE_SM8650,
                    GIVP_CP_NONPIXEL_START_SM8650, GIVP_CP_NONPIXEL_SIZE_SM8650);
                IOLog("GIULIA VPU: step=cp_done rc=%d ok=%u x=0x%llx,0x%llx\n",
                    cpRc, (unsigned)platformVpuLastState.cp_protect_ok,
                    (unsigned long long)platformVpuLastState.cp_scm_x[0],
                    (unsigned long long)platformVpuLastState.cp_scm_x[1]);
                IOSleep(40);
            } else {
                cpRc = cpAvailRc;
            }

            /* Phase 2: Full HFIv2 bring-up when apps_smmu SID 0x1940 mapped 0x25800000/0x25820000. */
            if (smmuOk) {
                IOLog("GIULIA VPU: step=hfi_boot\n");
                IOSleep(40);
                hfiRc = givp_hfi_init_queues(&vpuOps, &pol, &ring, &platformVpuLastState);
                if (hfiRc == GIVP_OK) {
                    /* 200 x 50us fast poll (10ms) + 2000 x 1ms yielding poll (2.0s)
                     * to accommodate 19.2 MHz XO clock (~28x slower than 533 MHz stock)
                     * without starving USB or watchdog. */
                    hfiRc = givp_hfi_boot_firmware(&vpuOps, &ring, &platformVpuLastState, 2200u);
                }
                IOLog("GIULIA VPU: step=hfi_boot_done rc=%d pre=0x%x ctrl=0x%x uc=0x%x/0x%x\n",
                    hfiRc, (unsigned)platformVpuLastState.ctrl_before_init,
                    (unsigned)platformVpuLastState.ctrl_status,
                    (unsigned)platformVpuLastState.uc_addr_rb,
                    (unsigned)platformVpuLastState.uc_size_rb);
                IOSleep(40);
                /* Emit full pre-shutdown diagnostics immediately while USB is alive. */
                givp_hfi_capture_boot_diag(&vpuOps, &bootDiag);
                givp_smmu_snapshot_fault(&smmuIo, &ctx->smmu);
                if (sfrVa && sfrVa[4] != 0u) {
                    size_t sn = 0u;
                    for (size_t si = 4u; si < 52u && sfrVa[si] != 0u; si++) {
                        uint8_t ch = sfrVa[si];
                        sfrMsg[sn++] = (ch >= 0x20u && ch <= 0x7eu) ? (char)ch : '_';
                    }
                    sfrMsg[sn] = '\0';
                }
                IOLog("GIULIA VPU: step=hfi_diag ctrl_init=0x%x tz=0x%x intr=0x%x pwr=0x%x clk=0x%x arg3=0x%x preset=0x%x\n",
                    (unsigned)bootDiag.ctrl_init_rb,
                    (unsigned)bootDiag.tz_cpu_status,
                    (unsigned)bootDiag.wrapper_intr_status,
                    (unsigned)bootDiag.wrapper_core_pwr_stat,
                    (unsigned)bootDiag.wrapper_core_clk_cfg,
                    (unsigned)bootDiag.sciacmdarg3_rb,
                    (unsigned)bootDiag.preset_a013c_rb);
                IOSleep(40);
                IOLog("GIULIA VPU: step=hfi_regs qtbl=0x%x/0x%x sfr=0x%x mmap=0x%x fsr=0x%x->0x%x far=0x%llx fsynr=0x%x/0x%x sfr_msg=%s\n",
                    (unsigned)bootDiag.qtbl_info_rb,
                    (unsigned)bootDiag.qtbl_addr_rb,
                    (unsigned)bootDiag.sfr_addr_rb,
                    (unsigned)bootDiag.mmap_addr_rb,
                    (unsigned)ctx->smmu.fault_fsr_init,
                    (unsigned)ctx->smmu.fault_fsr,
                    (unsigned long long)ctx->smmu.fault_far,
                    (unsigned)ctx->smmu.fault_fsynr0,
                    (unsigned)ctx->smmu.fault_fsynr1,
                    sfrMsg);
                IOSleep(40);
                IOLog("GIULIA VPU: step=hfi_trace pre=0x%x t0=0x%x s=0x%x/0x%x/0x%x/0x%x end=0x%x chg=%u/%u p=%u ms=%u\n",
                    (unsigned)platformVpuLastState.ctrl_init_pre,
                    (unsigned)platformVpuLastState.ctrl_init_t0,
                    (unsigned)platformVpuLastState.ctrl_init_samples[0],
                    (unsigned)platformVpuLastState.ctrl_init_samples[1],
                    (unsigned)platformVpuLastState.ctrl_init_samples[2],
                    (unsigned)platformVpuLastState.ctrl_init_samples[3],
                    (unsigned)platformVpuLastState.ctrl_init_rb,
                    (unsigned)platformVpuLastState.ctrl_init_changes,
                    (unsigned)platformVpuLastState.ctrl_status_changes,
                    (unsigned)platformVpuLastState.boot_polls,
                    (unsigned)(platformVpuLastState.boot_elapsed_us / 1000u));
                IOSleep(40);
                IOLog("GIULIA VPU: step=hfi_noc aon=0x%x idle=0x%x h2x=0x%x x2r=0x%x mctl=0x%x fin=0x%x e0=0x%x/%x e1=0x%x/%x e2=0x%x/%x e3=0x%x/%x\n",
                    (unsigned)bootDiag.aon_lpi_stat,
                    (unsigned)bootDiag.vcodec_idle0,
                    (unsigned)bootDiag.h2xsoftinten_rb,
                    (unsigned)bootDiag.x2rpmh_rb,
                    (unsigned)bootDiag.noc_erl_mainctl,
                    (unsigned)bootDiag.noc_sbm_faultinen0,
                    (unsigned)bootDiag.noc_errlog0_lo, (unsigned)bootDiag.noc_errlog0_hi,
                    (unsigned)bootDiag.noc_errlog1_lo, (unsigned)bootDiag.noc_errlog1_hi,
                    (unsigned)bootDiag.noc_errlog2_lo, (unsigned)bootDiag.noc_errlog2_hi,
                    (unsigned)bootDiag.noc_errlog3_lo, (unsigned)bootDiag.noc_errlog3_hi);
                IOSleep(40);
                {
                    uint32_t cRd = 0u, cWr = 0u, mRd = 0u, mWr = 0u, dRd = 0u, dWr = 0u;
                    uint32_t s0 = 0u, s1 = 0u, s2 = 0u, s3 = 0u, mm0 = 0u;
                    if (hfiVa) {
                        cRd = givp_dma_rd32(hfiVa + 288u + 0u * 56u + 48u);
                        cWr = givp_dma_rd32(hfiVa + 288u + 0u * 56u + 52u);
                        mRd = givp_dma_rd32(hfiVa + 288u + 1u * 56u + 48u);
                        mWr = givp_dma_rd32(hfiVa + 288u + 1u * 56u + 52u);
                        dRd = givp_dma_rd32(hfiVa + 288u + 2u * 56u + 48u);
                        dWr = givp_dma_rd32(hfiVa + 288u + 2u * 56u + 52u);
                    }
                    if (sfrVa) {
                        s0 = givp_dma_rd32(sfrVa + 0u);
                        s1 = givp_dma_rd32(sfrVa + 4u);
                        s2 = givp_dma_rd32(sfrVa + 8u);
                        s3 = givp_dma_rd32(sfrVa + 12u);
                    }
                    if (ring.mmap_va) {
                        mm0 = givp_dma_rd32(ring.mmap_va + 0u);
                    }
                    IOLog("GIULIA VPU: step=hfi_q cmd=%u/%u msg=%u/%u dbg=%u/%u sfr=0x%x/%x/%x/%x mmap0=0x%x rcg=0x%x/0x%x/%u\n",
                        (unsigned)cRd, (unsigned)cWr,
                        (unsigned)mRd, (unsigned)mWr,
                        (unsigned)dRd, (unsigned)dWr,
                        (unsigned)s0, (unsigned)s1, (unsigned)s2, (unsigned)s3,
                        (unsigned)mm0,
                        (unsigned)ctx->pwr.orig_mvs0_cmd,
                        (unsigned)ctx->pwr.orig_mvs0_cfg,
                        (unsigned)ctx->pwr.changed_mvs0_rcg);
                    IOSleep(40);
                }
                if (hfiRc == GIVP_OK) {
                    IOLog("GIULIA VPU: step=sys_init\n");
                    IOSleep(40);
                    hfiRc = givp_hfi_sys_init(&vpuOps, &ring, NULL, &platformVpuLastState, 2000u);
                    IOLog("GIULIA VPU: step=sys_init_done rc=%d ack=%u\n",
                        hfiRc, (unsigned)platformVpuLastState.hfi_sys_init_ack);
                    IOSleep(40);
                }
                if (hfiRc == GIVP_OK) {
                    IOLog("GIULIA VPU: step=img_ver\n");
                    IOSleep(40);
                    imgRc = givp_hfi_get_image_version(&vpuOps, &ring, &platformVpuLastState, 2000u);
                    IOLog("GIULIA VPU: step=img_ver_done rc=%d ver=%s\n",
                        imgRc,
                        platformVpuLastState.fw_image_version[0]
                            ? platformVpuLastState.fw_image_version : "-");
                    IOSleep(40);
                    if (full_hfi == 2u) {
                        struct givp_hfi_session_cfg scfg;
                        struct givp_hfi_session_result sres;
                        char sbuf[256];
                        givp_memzero(&scfg, sizeof(scfg));
                        givp_memzero(&sres, sizeof(sres));
                        scfg.session_id = 1u;
                        scfg.codec = GIVP_HFI_CODEC_DECODE_AVC;
                        scfg.width = 320u;
                        scfg.height = 240u;
                        scfg.color_format = GIVP_HFI_COLOR_FMT_NV12;
                        scfg.set_props = 1u;
                        scfg.open_polls = 2000u;
                        scfg.close_polls = 2000u;
                        (void)givp_hfi_session_probe_h264(&vpuOps, &ring,
                            &platformVpuLastState, &scfg, 0u,
                            giulia_vpu_session_log_cb, NULL, &sres);
                        sbuf[0] = '\0';
                        (void)giulia_iris_vpu_format_session_result(&sres, sbuf, sizeof(sbuf));
                        IOLog("GIULIA VPU: %s\n", sbuf);
                        IOSleep(40);
                    } else if (isDec) {
                        if (decBufsOk) {
                            struct givp_hfi_decode_cfg dcfg;
                            struct givp_hfi_decode_result dres;
                            char dbuf[512];
                            const uint32_t dpbStride = givp_hfi_dpb_qc08c_bytes(320u, 240u);
                            const uint32_t rawStride = givp_hfi_raw_nv12_bytes(320u, 240u);
                            givp_memzero(&dcfg, sizeof(dcfg));
                            givp_memzero(&dres, sizeof(dres));
                            dcfg.input_iova       = (uint64_t)GIVP_SMMU_HFI_DEC_BS_IOVA;
                            dcfg.persist_iova     = (uint64_t)GIVP_SMMU_HFI_DEC_PERSIST_IOVA;
                            dcfg.bin_iova         = (uint64_t)GIVP_SMMU_HFI_DEC_BIN_IOVA;
                            dcfg.comv_iova        = (uint64_t)GIVP_SMMU_HFI_DEC_COMV_IOVA;
                            dcfg.non_comv_iova    = isHevc ? UINT64_C(0x27000000) : (uint64_t)GIVP_SMMU_HFI_DEC_NONCOMV_IOVA;
                            dcfg.line_iova        = (uint64_t)GIVP_SMMU_HFI_DEC_LINE_IOVA;
                            dcfg.dpb_base_iova    = (uint64_t)GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA;
                            dcfg.raw_base_iova    = (uint64_t)GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA;
                            dcfg.session_id       = GIVP_DEFAULT_SESS_ID;
                            dcfg.width            = 320u;
                            dcfg.height           = 240u;
                            dcfg.color_format     = GIVP_HFI_COLOR_FMT_NV12;
                            dcfg.codec            = isHevc ? GIVP_HFI_CODEC_DECODE_HEVC : GIVP_HFI_CODEC_DECODE_AVC;
                            dcfg.input_buf_bytes  = GIVP_HFI_DEC_BITSTREAM_BYTES;
                            dcfg.input_data_bytes = isHevc ? GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES : GIVP_HFI_DEC_H264_IDR_320X240_BYTES;
                            dcfg.persist_bytes    = isHevc ? givp_hevc_persist_bytes(0u) : givp_hfi_h264_persist_bytes();
                            dcfg.bin_bytes        = isHevc ? givp_hevc_bin_bytes(320u, 240u, GIVP_HFI_NUM_VPP_PIPES_SM8650) : givp_hfi_h264_bin_bytes(320u, 240u, GIVP_HFI_NUM_VPP_PIPES_SM8650);
                            dcfg.comv_bytes       = isHevc ? givp_hevc_comv_bytes(320u, 240u, GIVP_HFI_DEC_COMV_POOL_COUNT) : givp_hfi_h264_comv_bytes(320u, 240u, GIVP_HFI_DEC_COMV_POOL_COUNT);
                            dcfg.comv_count       = GIVP_HFI_DEC_COMV_POOL_COUNT;
                            dcfg.non_comv_bytes   = isHevc ? givp_hevc_non_comv_bytes(320u, 240u) : givp_hfi_h264_non_comv_bytes(320u, 240u, GIVP_HFI_NUM_VPP_PIPES_SM8650);
                            dcfg.line_bytes       = isHevc ? givp_hevc_line_bytes(320u, 240u, 0u, GIVP_HFI_NUM_VPP_PIPES_SM8650) : givp_hfi_h264_line_bytes(320u, 240u, 1u, GIVP_HFI_NUM_VPP_PIPES_SM8650);
                            dcfg.dpb_stride_bytes = dpbStride;
                            dcfg.dpb_pool_count   = decDpbCount;
                            dcfg.raw_stride_bytes = rawStride;
                            dcfg.raw_pool_count   = decRawCount;
                            dcfg.open_polls       = 2000u;
                            dcfg.start_polls      = 2000u;
                            dcfg.dec_polls        = 1000u;
                            dcfg.output_polls     = 2500u;
                            dcfg.stop_polls       = 1000u;
                            dcfg.close_polls      = 2000u;
                            IOLog("GIULIA VPU: step=dec_buf codec=%u bs=0x%x/%u persist=0x%x/%u bin=0x%x/%u comv=0x%x/%u noncomv=0x%x/%u line=0x%x/%u dpb=0x%x/%u raw=0x%x/%u\n",
                                (unsigned)dcfg.codec,
                                (unsigned)GIVP_SMMU_HFI_DEC_BS_IOVA,
                                (unsigned)dcfg.input_data_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_PERSIST_IOVA,
                                (unsigned)dcfg.persist_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_BIN_IOVA,
                                (unsigned)dcfg.bin_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_COMV_IOVA,
                                (unsigned)dcfg.comv_bytes,
                                (unsigned)dcfg.non_comv_iova,
                                (unsigned)dcfg.non_comv_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_LINE_IOVA,
                                (unsigned)dcfg.line_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA,
                                (unsigned)dcfg.dpb_stride_bytes,
                                (unsigned)GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA,
                                (unsigned)dcfg.raw_stride_bytes);
                            IOSleep(40);
                            (void)givp_hfi_decode_h264_probe(&vpuOps, &ring,
                                &platformVpuLastState, &dcfg, 0u,
                                giulia_vpu_session_log_cb, NULL, &dres);
                            if (dres.out_buf_done > 0u) {
                                uint32_t outIdx = (dres.out_buf_done_idx < decRawCount)
                                    ? dres.out_buf_done_idx : 0u;
                                uint8_t *outVa = decRawVa[outIdx];
                                if (outVa) {
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
                                    givp_aarch64_cache_inval_va(outVa, (size_t)rawStride);
#endif
                                    givp_nv12_compute_stats(outVa, rawStride,
                                        320u, 240u, givp_align_up_u32(320u, 128u), &dres);
                                }
                            }
                            dbuf[0] = '\0';
                            (void)giulia_iris_vpu_format_decode_result(&dres, dbuf, sizeof(dbuf));
                            IOLog("GIULIA VPU: %s\n", dbuf);
                            giulia_vpu_notify_hw_state(
                                platformVpuLastState.wrapper_hw_version,
                                1u,
                                platformVpuLastState.fw_image_version,
                                1u,
                                smmuOk ? 1u : 0u,
                                dres.out_buf_done > 0u ? 1u : 0u,
                                dres.out_buf_done > 0u ? dcfg.input_data_bytes : 0u,
                                dres.out_buf_done > 0u ? rawStride : 0u,
                                0u);
                            IOSleep(40);
                        } else {
                            IOLog("GIULIA VPU: step=dec_buf_alloc_fail\n");
                            IOSleep(40);
                        }
                    }
                    pcRc = givp_hfi_sys_pc_prep(&vpuOps, &ring, &platformVpuLastState, 100u);
                    IOLog("GIULIA VPU: step=pc_prep_done rc=%d\n", pcRc);
                    IOSleep(40);
                }
                hfiPeakReady = platformVpuLastState.hfi_ready;
                hfiPeakInit  = platformVpuLastState.hfi_sys_init_ack;
                hfiPeakPc    = platformVpuLastState.hfi_pc_ready;
                /* Re-snapshot fault/SFR after any post-boot HFI messages. */
                givp_smmu_snapshot_fault(&smmuIo, &ctx->smmu);
                if (sfrVa && sfrVa[4] != 0u) {
                    size_t sn = 0u;
                    for (size_t si = 4u; si < 52u && sfrVa[si] != 0u; si++) {
                        uint8_t ch = sfrVa[si];
                        sfrMsg[sn++] = (ch >= 0x20u && ch <= 0x7eu) ? (char)ch : '_';
                    }
                    sfrMsg[sn] = '\0';
                }
            }
        } else {
            givp_smmu_snapshot_fault(&smmuIo, &ctx->smmu);
        }
        IOLog("GIULIA VPU: step=shutdown\n");
        IOSleep(40);
        sdRc = givp_pas_shutdown(&vpuOps, &platformVpuLastState);
        IOLog("GIULIA VPU: step=shutdown_done rc=%d\n", sdRc);
        IOSleep(40);
        if (sdRc == GIVP_OK && !platformVpuLastState.vpu_running && !platformVpuLastState.quarantined) {
            ctx->vpu_active = 0u;
        }
    } else {
        IOLog("GIULIA VPU: step=pas9_fail rc=%d step_id=%u\n",
            bootRc, (unsigned)platformVpuLastState.pas_step);
        IOSleep(40);
        if (!platformVpuLastState.vpu_running && !platformVpuLastState.quarantined) {
            ctx->vpu_active = 0u;
        }
    }

    /* Upstream teardown order (iris_core.c:22-27 / venus_hfi.c:863 / msm_vidc_iris33.c):
     *   1. PAS_SHUTDOWN(9) (done above while MVS0+MVS0C are ON and SMMU mapped)
     *   2. MVS0 HPG 6.1.1 MNoC LPI quiesce + AHB bridge reset + MVS0 off
     *   3. Controller HPG 6.1.2 quiesce (X2RPMH/CPU_NOC_LPI/DBG_LPI/QNS4PDXFIFO)
     *   4. MVS0C power/clock release
     *   5. SMMU detach & DMA/page-table free (only after VPU is powered off!) */
    if (mvs0Acquired && !platformVpuLastState.quarantined) {
        IOLog("GIULIA VPU: step=mvs0_lpi_off\n");
        IOSleep(40);
        lpiRc = givp_iris33_mvs0_lpi_quiesce(&vpuOps, &lpiStat);
        IOLog("GIULIA VPU: step=mvs0_lpi_done rc=%d lpi=0x%x\n", lpiRc, (unsigned)lpiStat);
        IOSleep(40);
        gmsp_vpu_mvs0_release(&pwrIo, &ctx->pwr);
        IOLog("GIULIA VPU: step=mvs0_off_done\n");
        IOSleep(40);
    }

    if (full_hfi && ctx->iris_rw.base && !platformVpuLastState.quarantined) {
        IOLog("GIULIA VPU: step=ctrl_quiesce\n");
        IOSleep(40);
        ctrlLpiRc = givp_iris33_controller_quiesce(&vpuOps, &cpuLpiStat, &dbgLpiStat);
        IOLog("GIULIA VPU: step=ctrl_quiesce_done rc=%d cpu_lpi=0x%x dbg_lpi=0x%x\n",
            ctrlLpiRc, (unsigned)cpuLpiStat, (unsigned)dbgLpiStat);
        IOSleep(40);
    }
    giulia_rw_aperture_close(&ctx->iris_rw);

    if (!platformVpuLastState.quarantined) {
        IOLog("GIULIA VPU: step=pwr_release\n");
        IOSleep(40);
        gmsp_vpu_power_release(&pwrIo, &ctx->pwr);
        IOLog("GIULIA VPU: step=pwr_release_done restore_ok=%u\n",
            (unsigned)(ctx->pwr.restore_failed ? 0u : 1u));
        IOSleep(40);
    }
    giulia_media_rw_ctx_release(&ctx->rw);

    int smmuDetachRc = GIVP_SMMU_OK;
    if (ctx->smmu.changed) {
        IOLog("GIULIA VPU: step=smmu_detach\n");
        IOSleep(40);
        smmuDetachRc = givp_smmu_detach(&smmuIo, &ctx->smmu);
        IOLog("GIULIA VPU: step=smmu_detach_done rc=%d\n", smmuDetachRc);
        IOSleep(40);
    }

    /* Retain DMA/page-table allocations if SMMU or PAS state is quarantined. */
    if (!ctx->smmu.quarantined && !platformVpuLastState.quarantined) {
        uint32_t ri;
        OSSafeReleaseNULL(ctx->smmu_tbl_mem);
        for (ri = 0u; ri < GIVP_HFI_DEC_RAW_POOL_MAX; ++ri) {
            OSSafeReleaseNULL(ctx->dec_raw_mem[ri]);
        }
        for (ri = 0u; ri < GIVP_HFI_DEC_DPB_POOL_MAX; ++ri) {
            OSSafeReleaseNULL(ctx->dec_dpb_mem[ri]);
        }
        OSSafeReleaseNULL(ctx->dec_bin_mem);
        OSSafeReleaseNULL(ctx->dec_line_mem);
        OSSafeReleaseNULL(ctx->dec_non_comv_mem);
        OSSafeReleaseNULL(ctx->dec_comv_mem);
        OSSafeReleaseNULL(ctx->dec_persist_mem);
        OSSafeReleaseNULL(ctx->dec_bs_mem);
        OSSafeReleaseNULL(ctx->sfr_mem);
        OSSafeReleaseNULL(ctx->hfi_mem);
    }
    if (ctx->smmu_extra) {
        IOFree(ctx->smmu_extra,
            (size_t)GIVP_HFI_DEC_SMMU_EXTRA_MAX * sizeof(struct givp_smmu_region));
        ctx->smmu_extra = NULL;
    }
    if (!platformVpuLastState.quarantined) {
        OSSafeReleaseNULL(ctx->mdt_mem);
    }
    giulia_rw_aperture_close(&ctx->smmu_rw);

    const uint64_t *scmX = (platformVpuLastState.fail_scm_x[0] != 0u ||
                            platformVpuLastState.fail_scm_x[1] != 0u)
        ? platformVpuLastState.fail_scm_x
        : platformVpuLastState.scm.last_output.x;
    unsigned smmuRestored = (!ctx->smmu.changed && !ctx->smmu.quarantined &&
                             smmuDetachRc == GIVP_SMMU_OK) ? 1u : 0u;

    char line[512];
    if (giulia_iris_vpu_format_status(&platformVpuLastState, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA VPU: start_detail mode=%s boot_rc=%d mvs0=%u/%d cp=%u/%d hfi_rc=%d img_rc=%d pc_rc=%d sd_rc=%d smmu=%d/%d cb=%u slot=%u peak=%u/%u/%u restored=%u/%u\n",
        mode, bootRc, mvs0Acquired, mvs0Rc,
        (unsigned)platformVpuLastState.cp_avail, cpRc, hfiRc, imgRc, pcRc, sdRc, smmuOk, smmuRc,
        (unsigned)ctx->smmu.cb, (unsigned)ctx->smmu.slot,
        (unsigned)hfiPeakReady, (unsigned)hfiPeakInit, (unsigned)hfiPeakPc,
        (unsigned)(ctx->pwr.restore_failed ? 0u : 1u), smmuRestored);
    IOLog("GIULIA VPU: boot_detail pa(mdt=0x%llx,hfi=0x%llx,sfr=0x%llx) iova=0x%x/0x%x ctrl_pre=0x%x uc_rb=0x%x/0x%x clk=0x%x lpi=%d/0x%x cp_x=0x%llx,0x%llx x=0x%llx,0x%llx wr=%u/%u/%u\n",
        (unsigned long long)ctx->last_mdt_pa,
        (unsigned long long)hfiPa, (unsigned long long)sfrPa,
        (unsigned)ring.qtbl_iova, (unsigned)ring.sfr_iova,
        (unsigned)platformVpuLastState.ctrl_before_init,
        (unsigned)platformVpuLastState.uc_addr_rb,
        (unsigned)platformVpuLastState.uc_size_rb,
        (unsigned)clkCfgRo, lpiRc, (unsigned)lpiStat,
        (unsigned long long)platformVpuLastState.cp_scm_x[0],
        (unsigned long long)platformVpuLastState.cp_scm_x[1],
        (unsigned long long)scmX[0], (unsigned long long)scmX[1],
        (unsigned)ctx->pwr.writes_gcc, (unsigned)ctx->pwr.writes_videocc,
        (unsigned)ctx->smmu.smmu_writes);
    IOLog("GIULIA VPU: smmu_detail idr=0x%x/0x%x/0x%x old=0x%x/0x%x fsr=0x%x->0x%x far=0x%llx fsynr=0x%x/0x%x chk=0x%x:0x%x/0x%x sfr=%s quar=%u/%u\n",
        (unsigned)ctx->smmu.idr0, (unsigned)ctx->smmu.idr1, (unsigned)ctx->smmu.idr2,
        (unsigned)ctx->smmu.old_smr, (unsigned)ctx->smmu.old_s2cr,
        (unsigned)ctx->smmu.fault_fsr_init, (unsigned)ctx->smmu.fault_fsr,
        (unsigned long long)ctx->smmu.fault_far,
        (unsigned)ctx->smmu.fault_fsynr0, (unsigned)ctx->smmu.fault_fsynr1,
        (unsigned)ctx->smmu.check_offset, (unsigned)ctx->smmu.check_value,
        (unsigned)ctx->smmu.check_expected, sfrMsg,
        (unsigned)platformVpuLastState.quarantined, (unsigned)ctx->smmu.quarantined);
    IOFree(ctx, sizeof(*ctx));
    giulia_vpu_fw_release(&fw);
}

static void giulia_platform_vpu_worker(void *arg, wait_result_t)
{
    unsigned full_hfi = (unsigned)(uintptr_t)arg;
    IOSleep(40);
    giulia_platform_vpu_run_impl(full_hfi);
    __atomic_store_n(&platformVpuWorkerBusy, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}
#endif

static void giulia_platform_vpu_launch(unsigned full_hfi)
{
    const char *mode = (full_hfi == 4u) ? "hevc_decode"
        : ((full_hfi == 3u) ? "h264_decode"
            : ((full_hfi == 2u) ? "h264" : (full_hfi ? "start" : "pas")));
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA VPU: %s disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n", mode);
        return;
    }
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
    if (__atomic_exchange_n(&platformVpuWorkerBusy, 1u, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA VPU: %s busy=1 writes=0\n", mode);
        return;
    }
    thread_t th = THREAD_NULL;
    kern_return_t kr = kernel_thread_start(giulia_platform_vpu_worker,
        (void *)(uintptr_t)full_hfi, &th);
    if (kr != KERN_SUCCESS) {
        __atomic_store_n(&platformVpuWorkerBusy, 0u, __ATOMIC_RELEASE);
        IOLog("GIULIA VPU: %s failed=thread-start kr=%d writes=0\n", mode, (int)kr);
        return;
    }
    thread_deallocate(th);
    IOLog("GIULIA VPU: queued mode=%s\n", mode);
#else
    IOLog("GIULIA VPU: %s unavailable in host test mode writes=0\n", mode);
#endif
}

/* ---- Wave 24B: Titan 880 Camera ICP v2.1 PAS 33 Bring-Up (platform.cam.status / platform.cam.pas) ---- */
static struct gicp_state platformCamLastState;
static uint8_t platformCamEverRan;

struct GiuliaCamFwView {
    IOMemoryDescriptor *desc;
    IOMemoryMap *map;
    const uint8_t *pack;
    uint64_t phys;
    size_t bytes;
    int pack_rc;
    uint32_t seg_count;
    uint32_t bss_overlay_count;
    uint32_t load_bytes;
    uint32_t mdt_bytes;
    uint8_t found;
    uint8_t valid_pack;
    uint8_t pin_matched;
};

static void giulia_cam_fw_release(struct GiuliaCamFwView *fw)
{
    if (!fw) {
        return;
    }
    OSSafeReleaseNULL(fw->map);
    OSSafeReleaseNULL(fw->desc);
    fw->pack = NULL;
    fw->phys = 0u;
    fw->bytes = 0u;
    fw->pack_rc = 0;
    fw->seg_count = 0u;
    fw->bss_overlay_count = 0u;
    fw->load_bytes = 0u;
    fw->mdt_bytes = 0u;
    fw->found = 0u;
    fw->valid_pack = 0u;
    fw->pin_matched = 0u;
}

static int giulia_cam_fw_find_and_verify(struct GiuliaCamFwView *fw,
    struct gicp_mem_policy *policy_out)
{
    if (!fw) {
        return -1;
    }
    gicp_memzero(fw, sizeof(*fw));
    fw->pack_rc = GICP_ERR_PACK;
    if (policy_out) {
        gicp_memzero(policy_out, sizeof(*policy_out));
    }
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
    if (policy_out) {
        policy_out->xnu_ram_base = (uint64_t)gPhysBase;
        policy_out->xnu_ram_bytes = (uint64_t)gPhysSize;
    }
    const struct mach_header_64 *h = &_mh_execute_header;
    if (h->magic != MH_MAGIC_64 || !h->ncmds || h->ncmds > 128u || h->sizeofcmds > 0x10000u) {
        return -1;
    }
    const uint8_t *p = (const uint8_t *)(h + 1);
    size_t left = (size_t)h->sizeofcmds;
    struct segment_command_64 found;
    gicp_memzero(&found, sizeof(found));
    int have = 0;
    for (uint32_t i = 0u; i < h->ncmds; i++) {
        struct load_command c;
        if (left < sizeof(c)) {
            return -1;
        }
        memcpy(&c, p, sizeof(c));
        if (c.cmdsize < 8u || (c.cmdsize & 7u) != 0u || (size_t)c.cmdsize > left) {
            return -1;
        }
        if (c.cmd == LC_SEGMENT_64) {
            if (c.cmdsize < sizeof(found)) {
                return -1;
            }
            struct segment_command_64 s;
            memcpy(&s, p, sizeof(s));
            if (!strncmp(s.segname, "__CAM_FW", 16)) {
                if (have || c.cmdsize != sizeof(s) || s.nsects != 0u || s.flags != 0u ||
                    s.maxprot != 1 || s.initprot != 1) {
                    return -1;
                }
                found = s;
                have = 1;
            }
        }
        p += c.cmdsize;
        left -= (size_t)c.cmdsize;
    }
    if (left != 0u || !have || found.filesize < (uint64_t)GICP_PACK_HEADER_BYTES ||
        found.filesize > (uint64_t)GICP_MAX_PACK_BYTES ||
        (found.filesize & (uint64_t)(GICP_PAGE_BYTES - 1u)) != 0u ||
        found.vmsize < found.filesize ||
        found.vmaddr < (uint64_t)gVirtBase ||
        found.vmaddr - (uint64_t)gVirtBase > (uint64_t)gPhysSize ||
        found.vmsize > (uint64_t)gPhysSize - (found.vmaddr - (uint64_t)gVirtBase) ||
        (uint64_t)gPhysBase > UINT64_MAX - (found.vmaddr - (uint64_t)gVirtBase)) {
        return -1;
    }
    fw->found = 1u;
    fw->phys = (uint64_t)gPhysBase + (found.vmaddr - (uint64_t)gVirtBase);
    fw->bytes = (size_t)found.filesize;
    fw->desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)fw->phys, (IOByteCount)fw->bytes, kIODirectionIn);
    fw->map = fw->desc ? fw->desc->map(kIOMapReadOnly | kIOMapCopybackCache) : NULL;
    if (!fw->map || fw->map->getVirtualAddress() == 0 ||
        fw->map->getLength() < (IOByteCount)fw->bytes) {
        giulia_cam_fw_release(fw);
        return -1;
    }
    fw->pack = (const uint8_t *)(uintptr_t)fw->map->getVirtualAddress();

    struct gicp_pack_plan *plan = (struct gicp_pack_plan *)IOMalloc(sizeof(*plan));
    if (!plan) {
        giulia_cam_fw_release(fw);
        return -1;
    }
    uint32_t ov_idx = 0u;
    int vrc = gicp_validate_pack(fw->pack, fw->bytes, NULL, policy_out, plan, &ov_idx);
    fw->pack_rc = vrc;
    if (vrc != GICP_OK) {
        IOFree(plan, sizeof(*plan));
        OSSafeReleaseNULL(fw->map);
        OSSafeReleaseNULL(fw->desc);
        fw->pack = NULL;
        return -1;
    }
    fw->seg_count = plan->seg_count;
    fw->bss_overlay_count = plan->bss_overlay_count;
    fw->load_bytes = plan->load_bytes;
    fw->mdt_bytes = plan->mdt_bytes;
    IOFree(plan, sizeof(*plan));
    fw->valid_pack = 1u;

    unsigned char digest[32];
    gwh_sha256(fw->pack, fw->bytes, digest);
    if (fw->bytes == (size_t)GICP_STOCK_PACK_BYTES &&
        gwh_equal(digest, gicp_stock_pack_sha256)) {
        fw->pin_matched = 1u;
    }
    return 0;
#else
    return -1;
#endif
}

static void giulia_platform_cam_status_run(void)
{
    if (__atomic_load_n(&platformCamWorkerBusy, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA CAM: status busy=1 writes=0\n");
        return;
    }
    struct GiuliaCamFwView fw;
    struct gicp_mem_policy pol;
    (void)giulia_cam_fw_find_and_verify(&fw, &pol);

    char line[512];
    if (giulia_camera_icp_format_status(&platformCamLastState, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA CAM: status ran=%u fw_seg=%u pack_ok=%u pin_ok=%u pack_rc=%d fw_bytes=%u pin_bytes=%u segs=%u ovl=%u phase=%s rc=%s hw_ver=0x%x sys=0x%x quar=%u writes=0\n",
        (unsigned)platformCamEverRan,
        (unsigned)fw.found, (unsigned)fw.valid_pack, (unsigned)fw.pin_matched,
        fw.pack_rc, (unsigned)fw.bytes, (unsigned)GICP_STOCK_PACK_BYTES,
        (unsigned)fw.seg_count, (unsigned)fw.bss_overlay_count,
        gicp_phase_name(platformCamLastState.phase),
        gicp_result_name(platformCamLastState.result),
        (unsigned)platformCamLastState.hw_version,
        (unsigned)platformCamLastState.sys_status,
        (unsigned)platformCamLastState.quarantined);

    uint32_t sen_n = 0u;
    const struct gicp_sensor_desc *sensors = gicp_ace5_sensors(&sen_n);
    int board_ok = (gicp_validate_board_table() == GICP_OK) ? 1 : 0;
    if (sensors && sen_n == GICP_ACE5_SENSOR_COUNT) {
        IOLog("GIULIA CAM: board sensors=%u tz_gpio_ok=%d [0:%s=%s, 1:%s=%s, 2:%s=%s, 3:%s=%s] writes=0\n",
            (unsigned)sen_n, board_ok,
            sensors[0].role, sensors[0].part_name,
            sensors[1].role, sensors[1].part_name,
            sensors[2].role, sensors[2].part_name,
            sensors[3].role, sensors[3].part_name);
    }
    giulia_cam_fw_release(&fw);
}

#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
struct GiuliaCamLiveCtx {
    struct GiuliaMediaRwCtx rw;
    struct gmsp_cam_power_lease pwr;
    struct GiuliaRwAperture icp_csr_ro;
    struct GiuliaRwAperture smmu_rw;
    struct givp_smmu_state smmu;
    IOBufferMemoryDescriptor *mdt_mem;
    IOBufferMemoryDescriptor *smmu_tbl_mem;
    IOBufferMemoryDescriptor *hfi_mem;
    IOBufferMemoryDescriptor *sec_heap_mem;
    struct givp_smmu_region *smmu_extra;
    uint64_t last_mdt_pa;
    uint32_t icp_active;
    uint32_t _pad;
};

static uint32_t giulia_cam_live_smmu_read32(void *cookie, uint32_t offset)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (!c || !c->smmu_rw.base || (offset & 3u) != 0u ||
        c->smmu_rw.bytes < 4u || offset > c->smmu_rw.bytes - 4u) {
        return 0xffffffffu;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    return gicp_aarch64_mmio_read32(c->smmu_rw.base, offset);
#else
    return *(const volatile uint32_t *)(c->smmu_rw.base + (uintptr_t)offset);
#endif
}

static void giulia_cam_live_smmu_write32(void *cookie, uint32_t offset, uint32_t value)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (!c || !c->smmu_rw.base || !c->smmu_rw.writable || (offset & 3u) != 0u ||
        c->smmu_rw.bytes < 4u || offset > c->smmu_rw.bytes - 4u) {
        return;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    gicp_aarch64_mmio_write32(c->smmu_rw.base, offset, value);
#else
    *(volatile uint32_t *)(c->smmu_rw.base + (uintptr_t)offset) = value;
#endif
}

static int giulia_cam_live_smmu_quiescent(void *cookie)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    return (c && !c->icp_active) ? 1 : 0;
}

static int giulia_cam_live_smmu_clean(void *cookie, const void *va, size_t bytes)
{
    (void)cookie;
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    if (va && bytes > 0u) {
        gicp_aarch64_cache_clean_va(va, bytes);
    } else {
        __asm__ volatile("dsb sy" ::: "memory");
    }
#else
    (void)va;
    (void)bytes;
#endif
    return 0;
}

static int giulia_cam_live_authorize(void *cookie, uint32_t op_tag)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    (void)op_tag;
    return (c && c->pwr.active) ? 1 : 0;
}

static int giulia_cam_live_scm_call(void *cookie, struct ggs_regs *regs)
{
    (void)cookie;
#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
    return gspp_aarch64_smc_call(NULL, regs);
#else
    (void)regs;
    return -1;
#endif
}

static int giulia_cam_live_delay_us(void *cookie, uint32_t us)
{
    return giulia_media_rw_delay_us(cookie, us);
}

static int giulia_cam_live_mdt_alloc(void *cookie, const uint8_t *mdt, size_t mdt_bytes,
    uint64_t *out_pa)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (!c || !mdt || !mdt_bytes || !out_pa || c->mdt_mem) {
        return -1;
    }
    size_t allocBytes = (mdt_bytes + 0x3fffu) & ~(size_t)0x3fffu;
    if (!allocBytes || allocBytes > 0x100000u) {
        return -1;
    }
    IOBufferMemoryDescriptor *mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        allocBytes, 0x4000u);
    if (!mem) {
        return -1;
    }
    IOByteCount span = 0u;
    uint64_t pa = (uint64_t)mem->getPhysicalSegment(0u, &span, kIOMemoryMapperNone);
    uint8_t *cpu = (uint8_t *)mem->getBytesNoCopy();
    if (!cpu || span < (IOByteCount)allocBytes || (pa & 0x3fffULL) != 0ULL ||
        pa >= GICP_MAX_DMA_PA_LIMIT || allocBytes > GICP_MAX_DMA_PA_LIMIT - pa) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    volatile uint8_t *dst = (volatile uint8_t *)cpu;
    for (size_t i = 0u; i < mdt_bytes; i++) {
        dst[i] = mdt[i];
    }
    for (size_t i = mdt_bytes; i < allocBytes; i++) {
        dst[i] = 0u;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    gicp_aarch64_cache_clean_va(cpu, allocBytes);
#endif
    c->mdt_mem = mem;
    c->last_mdt_pa = pa;
    *out_pa = pa;
    return 0;
}

static void giulia_cam_live_mdt_free(void *cookie)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (c) {
        OSSafeReleaseNULL(c->mdt_mem);
    }
}

static int giulia_cam_live_wc_write_chunk(void *cookie, uint64_t phys_addr,
    const uint8_t *src, size_t bytes)
{
    (void)cookie;
    if (!bytes || bytes > (size_t)GICP_MAX_COPY_CHUNK_BYTES ||
        phys_addr < GICP_CARVEOUT_PHYS ||
        phys_addr - GICP_CARVEOUT_PHYS > (uint64_t)GICP_CARVEOUT_BYTES ||
        bytes > (size_t)((uint64_t)GICP_CARVEOUT_BYTES - (phys_addr - GICP_CARVEOUT_PHYS))) {
        return -1;
    }
    uint64_t mapPa = phys_addr & ~UINT64_C(0xfff);
    size_t lead = (size_t)(phys_addr - mapPa);
    size_t mapBytes = (lead + bytes + 0xfffu) & ~(size_t)0xfffu;
    if (mapPa < GICP_CARVEOUT_PHYS ||
        mapBytes > (size_t)((uint64_t)GICP_CARVEOUT_BYTES - (mapPa - GICP_CARVEOUT_PHYS))) {
        return -1;
    }
    IOMemoryDescriptor *desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)mapPa, (IOByteCount)mapBytes, kIODirectionInOut);
    IOMemoryMap *map = desc ? desc->map(kIOMapWriteCombineCache) : NULL;
    if (!map || map->getVirtualAddress() == 0 || map->getLength() < (IOByteCount)mapBytes) {
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(desc);
        return -1;
    }
    uint8_t *base = (uint8_t *)(uintptr_t)map->getVirtualAddress();
    volatile uint8_t *dst = (volatile uint8_t *)(base + lead);
    if (src) {
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = src[i];
        }
    } else {
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = 0u;
        }
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    gicp_aarch64_cache_clean_va(base, mapBytes);
#endif
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(desc);
    return 0;
}

static int giulia_cam_live_cache_clean(void *cookie, uint64_t phys_addr,
    const void *va, size_t bytes)
{
    (void)cookie;
    (void)phys_addr;
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    if (va && bytes > 0u) {
        gicp_aarch64_cache_clean_va(va, bytes);
    } else {
        __asm__ volatile("dsb sy" ::: "memory");
    }
#else
    (void)va;
    (void)bytes;
#endif
    return 0;
}

static uint32_t giulia_cam_live_mmio_read32(void *cookie, uint32_t offset)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (!c || !c->icp_csr_ro.base || (offset & 3u) != 0u ||
        c->icp_csr_ro.bytes < 4u || offset > c->icp_csr_ro.bytes - 4u) {
        return 0xffffffffu;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    return gicp_aarch64_mmio_read32(c->icp_csr_ro.base, offset);
#else
    return *(const volatile uint32_t *)(c->icp_csr_ro.base + (uintptr_t)offset);
#endif
}

static void giulia_cam_live_mmio_write32(void *cookie, uint32_t offset, uint32_t value)
{
    struct GiuliaCamLiveCtx *c = (struct GiuliaCamLiveCtx *)cookie;
    if (!c || !c->icp_csr_ro.base || !c->icp_csr_ro.writable || (offset & 3u) != 0u ||
        c->icp_csr_ro.bytes < 4u || offset > c->icp_csr_ro.bytes - 4u) {
        return;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    gicp_aarch64_mmio_write32(c->icp_csr_ro.base, offset, value);
#else
    *(volatile uint32_t *)(c->icp_csr_ro.base + (uintptr_t)offset) = value;
#endif
}

static void giulia_platform_cam_pas_run_impl(unsigned run_hfi)
{
    const char *mode = run_hfi ? "hfi" : "pas";
    struct GiuliaCamFwView fw;
    struct gicp_mem_policy pol;
    if (giulia_cam_fw_find_and_verify(&fw, &pol) != 0 || !fw.valid_pack || !fw.pin_matched) {
        IOLog("GIULIA CAM: %s rejected fw_seg=%u pack_ok=%u pin_ok=%u pack_rc=%d bytes=%u writes=0\n",
            mode, (unsigned)fw.found, (unsigned)fw.valid_pack, (unsigned)fw.pin_matched,
            fw.pack_rc, (unsigned)fw.bytes);
        giulia_cam_fw_release(&fw);
        return;
    }

    struct GiuliaCamLiveCtx *ctx = (struct GiuliaCamLiveCtx *)IOMalloc(sizeof(*ctx));
    if (!ctx) {
        IOLog("GIULIA CAM: %s failed=nomem writes=0\n", mode);
        giulia_cam_fw_release(&fw);
        return;
    }
    gicp_memzero(ctx, sizeof(*ctx));
    gicp_memzero(&platformCamLastState, sizeof(platformCamLastState));
    platformCamEverRan = 1u;

    const struct gmsp_live_io pwrIo = {
        &ctx->rw,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    IOLog("GIULIA CAM: step=pwr_titan mode=%s\n", mode);
    IOSleep(40);
    int pwrRc = gmsp_cam_power_acquire(&pwrIo, &ctx->pwr);
    if (pwrRc != GMSP_OK) {
        platformCamLastState.phase = GICP_PHASE_FAILED;
        platformCamLastState.result = GICP_ERR_PREREQ;
        platformCamLastState.backend_rc = pwrRc;
        IOLog("GIULIA CAM: %s titan_power_rc=%d restored=%u\n",
            mode, pwrRc, (unsigned)(ctx->pwr.restore_failed ? 0u : 1u));
        giulia_media_rw_ctx_release(&ctx->rw);
        IOFree(ctx, sizeof(*ctx));
        giulia_cam_fw_release(&fw);
        return;
    }
    IOLog("GIULIA CAM: step=pwr_titan_ok gdscr=0x%x icp_ahb=0x%x icp_clk=0x%x\n",
        (unsigned)ctx->pwr.titan_gdscr_on,
        (unsigned)ctx->pwr.icp_ahb_on,
        (unsigned)ctx->pwr.icp_clk_on);
    IOSleep(40);

    int nocRc = GMSP_OK;
    if (run_hfi) {
        IOLog("GIULIA CAM: step=pwr_camnoc\n");
        IOSleep(40);
        nocRc = gmsp_cam_noc_acquire(&pwrIo, &ctx->pwr);
        IOLog("GIULIA CAM: step=pwr_camnoc_done rc=%d nrt=0x%x\n",
            nocRc, (unsigned)ctx->pwr.camnoc_nrt_on);
        IOSleep(40);
        if (nocRc != GMSP_OK) {
            platformCamLastState.phase = GICP_PHASE_FAILED;
            platformCamLastState.result = GICP_ERR_PREREQ;
            platformCamLastState.backend_rc = nocRc;
            gmsp_cam_power_release(&pwrIo, &ctx->pwr);
            giulia_media_rw_ctx_release(&ctx->rw);
            IOFree(ctx, sizeof(*ctx));
            giulia_cam_fw_release(&fw);
            return;
        }
    }

    if (giulia_rw_aperture_open(&ctx->icp_csr_ro, GICP_CSR_PHYS, GICP_CSR_BYTES,
            run_hfi ? 1u : 0u) != 0) {
        platformCamLastState.phase = GICP_PHASE_FAILED;
        platformCamLastState.result = GICP_ERR_PREREQ;
        gmsp_cam_power_release(&pwrIo, &ctx->pwr);
        giulia_media_rw_ctx_release(&ctx->rw);
        IOFree(ctx, sizeof(*ctx));
        giulia_cam_fw_release(&fw);
        IOLog("GIULIA CAM: %s failed=icp-csr-map restored=1\n", mode);
        return;
    }

    const struct givp_smmu_io smmuIo = {
        ctx,
        giulia_cam_live_smmu_read32,
        giulia_cam_live_smmu_write32,
        giulia_cam_live_delay_us,
        giulia_cam_live_smmu_quiescent,
        giulia_cam_live_smmu_clean
    };
    struct gicp_hfi_ring ring;
    gicp_memzero(&ring, sizeof(ring));
    int smmuOk = 0;
    int smmuRc = -1;
    uint8_t *hfiVa = NULL;
    uint64_t hfiPa = 0u;
    uint32_t extraCount = 0u;

    if (run_hfi) {
        ctx->smmu_extra = (struct givp_smmu_region *)IOMalloc(
            256u * sizeof(struct givp_smmu_region));
        int smmuOpen = giulia_rw_aperture_open(
            &ctx->smmu_rw, GIVP_APPS_SMMU_PHYS, GIVP_APPS_SMMU_BYTES, 1u);
        ctx->smmu_tbl_mem = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task,
            kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
            kIOMemoryMapperNone | kIOMapInhibitCache,
            (size_t)GIVP_SMMU_TABLES_BYTES, 0x4000u);
        ctx->hfi_mem = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task,
            kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
            kIOMemoryMapperNone | kIOMapWriteCombineCache,
            (size_t)GICP_HFI_SLAB_BYTES, 0x4000u);
        uint8_t *secHeapVa = NULL;
        int secOk = (ctx->smmu_extra != NULL)
            ? giulia_vpu_alloc_dec_buf(
                &ctx->sec_heap_mem, &secHeapVa,
                GICP_HFI_STOCK_SEC_HEAP_BYTES, GICP_IOVA_SEC_HEAP,
                NULL, 0u, ctx->smmu_extra, 256u, &extraCount)
            : -1;
        if (smmuOpen == 0 && ctx->smmu_tbl_mem && ctx->hfi_mem && secOk == 0) {
            IOByteCount tblSpan = 0u;
            IOByteCount hfiSpan = 0u;
            uint64_t tblPa = (uint64_t)ctx->smmu_tbl_mem->getPhysicalSegment(
                0u, &tblSpan, kIOMemoryMapperNone);
            uint64_t *tblVa = (uint64_t *)ctx->smmu_tbl_mem->getBytesNoCopy();
            hfiPa = (uint64_t)ctx->hfi_mem->getPhysicalSegment(
                0u, &hfiSpan, kIOMemoryMapperNone);
            hfiVa = (uint8_t *)ctx->hfi_mem->getBytesNoCopy();
            if (tblVa && hfiVa &&
                tblSpan >= (IOByteCount)GIVP_SMMU_TABLES_BYTES &&
                hfiSpan >= (IOByteCount)GICP_HFI_SLAB_BYTES) {
                struct givp_smmu_map_spec spec;
                givp_memzero(&spec, sizeof(spec));
                spec.table_pa           = tblPa;
                spec.qtbl_pa            = hfiPa;
                spec.qtbl_iova          = GICP_IOVA_QTBL;
                spec.qtbl_bytes         = GICP_HFI_SLAB_BYTES;
                spec.extra_regions      = ctx->smmu_extra;
                spec.extra_region_count = extraCount;
                spec.sid                = GICP_SMMU_SID_ICP;
                spec.extra_sid_count    = 4u;
                spec.extra_sids[0]      = GICP_SMMU_SID_ICP_EXTRA0;
                spec.extra_sids[1]      = GICP_SMMU_SID_ICP_EXTRA1;
                spec.extra_sids[2]      = GICP_SMMU_SID_ICP_EXTRA2;
                spec.extra_sids[3]      = GICP_SMMU_SID_ICP_EXTRA3;
                spec.use_wb_pte         = 0u;
                spec.tables_bytes       = GIVP_SMMU_TABLES_BYTES;
                IOLog("GIULIA CAM: step=smmu sid=0x%x+4(0x1800,0x1840,0x1880,0x18c0) extra=%u\n",
                    (unsigned)GICP_SMMU_SID_ICP, (unsigned)extraCount);
                IOSleep(40);
                smmuRc = givp_smmu_attach(&smmuIo, &spec, tblVa, &ctx->smmu);
                smmuOk = (smmuRc == GIVP_SMMU_OK) ? 1 : 0;
                IOLog("GIULIA CAM: step=smmu_done ok=%d rc=%d cb=%u slot=%u esids=%u\n",
                    smmuOk, smmuRc, (unsigned)ctx->smmu.cb, (unsigned)ctx->smmu.slot,
                    (unsigned)ctx->smmu.extra_sid_attached);
                IOSleep(40);
            }
        }
        if (!smmuOk) {
            IOLog("GIULIA CAM: step=smmu_fail rc=%d open=%d sec=%d\n",
                smmuRc, smmuOpen, secOk);
            IOSleep(40);
        }
    }

    const struct gicp_ops camOps = {
        ctx,
        giulia_cam_live_authorize,
        NULL,
        NULL,
        giulia_cam_live_scm_call,
        giulia_cam_live_delay_us,
        giulia_cam_live_mdt_alloc,
        giulia_cam_live_mdt_free,
        giulia_cam_live_wc_write_chunk,
        giulia_cam_live_cache_clean,
        giulia_cam_live_mmio_read32,
        giulia_cam_live_mmio_write32
    };

    uint32_t hwVerPre = giulia_cam_live_mmio_read32(ctx, GICP_REG_HW_VERSION);
    uint32_t sysPre = giulia_cam_live_mmio_read32(ctx, GICP_REG_SYS_STATUS);
    uint32_t dbgPost = 0u;
    uint32_t pfaultPost = 0u;
    int bootRc = -1;
    int qInitRc = -1;
    int hfiBootRc = -1;
    int sysInitRc = -1;
    int ubwcRc = -1;
    int pingRc = -1;
    int pcRc = -1;
    int sdRc = -1;
    char sfrMsg[64];
    sfrMsg[0] = '-';
    sfrMsg[1] = '\0';

    if (!run_hfi || smmuOk) {
        IOLog("GIULIA CAM ICP: step=pas33_boot hw_pre=0x%x sys_pre=0x%x\n",
            (unsigned)hwVerPre, (unsigned)sysPre);
        IOSleep(40);
        ctx->icp_active = 1u;
        bootRc = gicp_pas_boot(&camOps, &platformCamLastState,
            fw.pack, fw.bytes, gicp_stock_pack_sha256, &pol);
    }

    if (bootRc == GICP_OK) {
        platformCamLastState.hw_version = giulia_cam_live_mmio_read32(ctx, GICP_REG_HW_VERSION);
        platformCamLastState.sys_status = giulia_cam_live_mmio_read32(ctx, GICP_REG_SYS_STATUS);
        platformCamLastState.fw_version = giulia_cam_live_mmio_read32(ctx, GICP_REG_FW_VERSION);
        platformCamLastState.init_resp = giulia_cam_live_mmio_read32(ctx, GICP_REG_ICP_HOST_INIT_RESP);
        dbgPost = giulia_cam_live_mmio_read32(ctx, GICP_REG_CSR_DBG_STATUS);
        pfaultPost = giulia_cam_live_mmio_read32(ctx, GICP_REG_PFAULT_INFO);
        platformCamLastState.last_irq_status = giulia_cam_live_mmio_read32(ctx, GICP_REG_OB_IRQ_STATUS);
        IOLog("GIULIA CAM: step=pas33_ok dt_ver=0x%x csr0=0x%x fw=0x%x init_resp=0x%x dbg=0x%x pfault=0x%x irq=0x%x\n",
            (unsigned)GICP_HW_VERSION_V2_1,
            (unsigned)platformCamLastState.hw_version,
            (unsigned)platformCamLastState.fw_version,
            (unsigned)platformCamLastState.init_resp,
            (unsigned)dbgPost,
            (unsigned)pfaultPost,
            (unsigned)platformCamLastState.last_irq_status);
        IOSleep(40);

        if (run_hfi && smmuOk && hfiVa) {
            ring.qtbl_va           = hfiVa + 0x00000u;
            ring.cmd_q_va          = hfiVa + 0x02000u;
            ring.msg_q_va          = hfiVa + 0x05000u;
            ring.dbg_q_va          = hfiVa + 0x08000u;
            ring.sfr_va            = hfiVa + 0x22000u;
            ring.qtbl_phys         = hfiPa + 0x00000u;
            ring.cmd_q_phys        = hfiPa + 0x02000u;
            ring.msg_q_phys        = hfiPa + 0x05000u;
            ring.dbg_q_phys        = hfiPa + 0x08000u;
            ring.sfr_phys          = hfiPa + 0x22000u;
            ring.qtbl_iova         = GICP_IOVA_QTBL;
            ring.cmd_q_iova        = GICP_IOVA_CMD_Q;
            ring.msg_q_iova        = GICP_IOVA_MSG_Q;
            ring.dbg_q_iova        = GICP_IOVA_DBG_Q;
            ring.sfr_iova          = GICP_IOVA_SFR;
            ring.cmd_q_bytes       = GICP_HFI_DEFAULT_CMD_Q_BYTES;
            ring.msg_q_bytes       = GICP_HFI_DEFAULT_MSG_Q_BYTES;
            ring.dbg_q_bytes       = GICP_HFI_STOCK_DBG_Q_BYTES;
            ring.sec_heap_iova     = GICP_IOVA_SEC_HEAP;
            ring.sec_heap_bytes    = GICP_HFI_STOCK_SEC_HEAP_BYTES;
            ring.fw_uncached_iova  = GICP_IOVA_FW_UNCACHED_BASE;
            ring.fw_uncached_bytes = GICP_IOVA_FW_UNCACHED_BYTES;
            ring.shmem_iova        = GICP_IOVA_SHMEM_BASE;
            ring.shmem_bytes       = GICP_IOVA_SHMEM_BYTES;
            ring.io_region_iova    = GICP_IOVA_IO_BASE;
            ring.io_region_bytes   = GICP_IOVA_IO_BYTES;
            ring.event_mode        = 0u; /* INTR_MODE (matches Ace 5 cam_icp_hw_mgr.c) */

            qInitRc = gicp_hfi_init_queues(&camOps, &pol, &ring, &platformCamLastState);
            IOLog("GIULIA CAM: step=hfi_q_done rc=%d qtbl=0x%x cmd=0x%x msg=0x%x dbg=0x%x sfr=0x%x heap=0x%x\n",
                qInitRc,
                (unsigned)ring.qtbl_iova, (unsigned)ring.cmd_q_iova,
                (unsigned)ring.msg_q_iova, (unsigned)ring.dbg_q_iova,
                (unsigned)ring.sfr_iova, (unsigned)ring.sec_heap_iova);
            IOSleep(40);

            if (qInitRc == GICP_OK) {
                IOLog("GIULIA CAM: step=hfi_handshake\n");
                IOSleep(40);
                hfiBootRc = gicp_hfi_boot_handshake(&camOps, &ring,
                    &platformCamLastState, 30000u);
                dbgPost = giulia_cam_live_mmio_read32(ctx, GICP_REG_CSR_DBG_STATUS);
                pfaultPost = giulia_cam_live_mmio_read32(ctx, GICP_REG_PFAULT_INFO);
                {
                    uint32_t gp0 = giulia_cam_live_mmio_read32(ctx, GICP_GP_BASE + 0x00u);
                    uint32_t gp2 = giulia_cam_live_mmio_read32(ctx, GICP_REG_HOST_ICP_INIT_REQ);
                    uint32_t gp6 = giulia_cam_live_mmio_read32(ctx, GICP_REG_QTBL_PTR);
                    IOLog("GIULIA CAM: step=hfi_handshake_done rc=%d resp=0x%x fw=0x%x dbg=0x%x pfault=0x%x gp=0x%x/0x%x/0x%x\n",
                        hfiBootRc,
                        (unsigned)platformCamLastState.init_resp,
                        (unsigned)platformCamLastState.fw_version,
                        (unsigned)dbgPost, (unsigned)pfaultPost,
                        (unsigned)gp0, (unsigned)gp2, (unsigned)gp6);
                }
                IOSleep(40);
            }

            if (hfiBootRc == GICP_OK) {
                IOLog("GIULIA CAM: step=hfi_sys_init\n");
                IOSleep(40);
                sysInitRc = gicp_hfi_send_sys_init(&camOps, &ring,
                    &platformCamLastState, 5000u);
                IOLog("GIULIA CAM: step=hfi_sys_init_done rc=%d ack=%u irq=0x%x msg=0x%x\n",
                    sysInitRc, (unsigned)platformCamLastState.hfi_sys_init_ack,
                    (unsigned)platformCamLastState.last_irq_status,
                    (unsigned)platformCamLastState.last_msg_type);
                IOSleep(40);
            }

            if (sysInitRc == GICP_OK) {
                ubwcRc = gicp_hfi_send_ubwc_cfg_ext(&camOps, &ring, NULL,
                    &platformCamLastState);
                IOLog("GIULIA CAM: step=hfi_ubwc_done rc=%d\n", ubwcRc);
                IOSleep(40);

                pingRc = gicp_hfi_send_ping(&camOps, &ring,
                    UINT64_C(0x4749554c49413235), &platformCamLastState, 5000u);
                IOLog("GIULIA CAM: step=hfi_ping_done rc=%d ack=%u\n",
                    pingRc, (unsigned)platformCamLastState.hfi_ping_ack);
                IOSleep(40);

                pcRc = gicp_hfi_send_pc_prep(&camOps, &ring,
                    &platformCamLastState, 5000u);
                IOLog("GIULIA CAM: step=hfi_pc_prep_done rc=%d pc=%u\n",
                    pcRc, (unsigned)platformCamLastState.hfi_pc_ready);
                IOSleep(40);
            }

            givp_smmu_snapshot_fault(&smmuIo, &ctx->smmu);
            {
                const volatile uint8_t *sfr = (const volatile uint8_t *)ring.sfr_va;
                if (sfr && sfr[4] != 0u) {
                    size_t sn = 0u;
                    for (size_t si = 4u; si < 60u && sfr[si] != 0u; ++si) {
                        uint8_t ch = sfr[si];
                        sfrMsg[sn++] = (ch >= 0x20u && ch <= 0x7eu) ? (char)ch : '_';
                    }
                    sfrMsg[sn] = '\0';
                }
            }
        }

        IOLog("GIULIA CAM: step=shutdown\n");
        IOSleep(40);
        sdRc = gicp_pas_shutdown(&camOps, &platformCamLastState);
        IOLog("GIULIA CAM: step=shutdown_done rc=%d\n", sdRc);
        IOSleep(40);
        if (sdRc == GICP_OK && !platformCamLastState.icp_running &&
            !platformCamLastState.quarantined) {
            ctx->icp_active = 0u;
        }
    } else {
        if (!platformCamLastState.icp_running && !platformCamLastState.quarantined) {
            ctx->icp_active = 0u;
        }
        platformCamLastState.hw_version = hwVerPre;
        platformCamLastState.sys_status = sysPre;
        IOLog("GIULIA CAM: step=pas33_fail rc=%d backend=%d hw_pre=0x%x\n",
            bootRc, (int)platformCamLastState.backend_rc, (unsigned)hwVerPre);
        IOSleep(40);
    }

    giulia_rw_aperture_close(&ctx->icp_csr_ro);

    if (!platformCamLastState.quarantined) {
        IOLog("GIULIA CAM: step=pwr_release\n");
        IOSleep(40);
        gmsp_cam_power_release(&pwrIo, &ctx->pwr);
        IOLog("GIULIA CAM: step=pwr_release_done restore_ok=%u\n",
            (unsigned)(ctx->pwr.restore_failed ? 0u : 1u));
        IOSleep(40);
        OSSafeReleaseNULL(ctx->mdt_mem);
    }
    giulia_media_rw_ctx_release(&ctx->rw);

    int smmuDetachRc = GIVP_SMMU_OK;
    if (ctx->smmu.changed) {
        IOLog("GIULIA CAM: step=smmu_detach\n");
        IOSleep(40);
        smmuDetachRc = givp_smmu_detach(&smmuIo, &ctx->smmu);
        IOLog("GIULIA CAM: step=smmu_detach_done rc=%d\n", smmuDetachRc);
        IOSleep(40);
    }
    if (!ctx->smmu.quarantined && !platformCamLastState.quarantined) {
        OSSafeReleaseNULL(ctx->smmu_tbl_mem);
        OSSafeReleaseNULL(ctx->sec_heap_mem);
        OSSafeReleaseNULL(ctx->hfi_mem);
    }
    if (ctx->smmu_extra) {
        IOFree(ctx->smmu_extra, 256u * sizeof(struct givp_smmu_region));
        ctx->smmu_extra = NULL;
    }
    giulia_rw_aperture_close(&ctx->smmu_rw);

    const uint64_t *scmX = (platformCamLastState.fail_scm_x[0] != 0u ||
                            platformCamLastState.fail_scm_x[1] != 0u)
        ? platformCamLastState.fail_scm_x
        : platformCamLastState.scm.last_output.x;
    unsigned smmuRestored = (!run_hfi || (!ctx->smmu.changed && !ctx->smmu.quarantined &&
                             smmuDetachRc == GIVP_SMMU_OK)) ? 1u : 0u;

    char line[512];
    if (giulia_camera_icp_format_status(&platformCamLastState, line, sizeof(line)) > 0u) {
        IOLog("%s\n", line);
    }
    IOLog("GIULIA CAM: pas_detail mode=%s boot_rc=%d hfi=%d/%d/%d/%d/%d sd_rc=%d mdt_pa=0x%llx fw=0x%x resp=0x%x dbg=0x%x pfault=0x%x x=0x%llx,0x%llx wr(gcc=%u,camcc=%u,smmu=%u) restored=%u/%u quar=%u/%u\n",
        mode, bootRc, qInitRc, hfiBootRc, sysInitRc, pingRc, pcRc, sdRc,
        (unsigned long long)ctx->last_mdt_pa,
        (unsigned)platformCamLastState.fw_version,
        (unsigned)platformCamLastState.init_resp,
        (unsigned)dbgPost, (unsigned)pfaultPost,
        (unsigned long long)scmX[0], (unsigned long long)scmX[1],
        (unsigned)ctx->pwr.writes_gcc, (unsigned)ctx->pwr.writes_camcc,
        (unsigned)ctx->smmu.smmu_writes,
        (unsigned)(ctx->pwr.restore_failed ? 0u : 1u), smmuRestored,
        (unsigned)platformCamLastState.quarantined, (unsigned)ctx->smmu.quarantined);
    if (run_hfi) {
        IOLog("GIULIA CAM: smmu_detail cb=%u slot=%u fsr=0x%x->0x%x far=0x%llx fsynr=0x%x/0x%x gfsr=0x%x gfar=0x%llx gfsynr=0x%x/0x%x sfr=%s\n",
            (unsigned)ctx->smmu.cb, (unsigned)ctx->smmu.slot,
            (unsigned)ctx->smmu.fault_fsr_init, (unsigned)ctx->smmu.fault_fsr,
            (unsigned long long)ctx->smmu.fault_far,
            (unsigned)ctx->smmu.fault_fsynr0, (unsigned)ctx->smmu.fault_fsynr1,
            (unsigned)ctx->smmu.gfault_fsr,
            (unsigned long long)ctx->smmu.gfault_far,
            (unsigned)ctx->smmu.gfault_fsynr0, (unsigned)ctx->smmu.gfault_fsynr1,
            sfrMsg);
    }
    IOFree(ctx, sizeof(*ctx));
    giulia_cam_fw_release(&fw);
}

static uint32_t giulia_cam_cci_rd32(void *cookie, uint32_t offset)
{
    struct GiuliaRwAperture *ap = (struct GiuliaRwAperture *)cookie;
    if (!ap || !ap->base || (offset & 3u) != 0u || ap->bytes < 4u || offset > ap->bytes - 4u) {
        return UINT32_C(0xffffffff);
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    return gicp_aarch64_mmio_read32(ap->base, offset);
#else
    return *(const volatile uint32_t *)(ap->base + (uintptr_t)offset);
#endif
}

static void giulia_cam_cci_wr32(void *cookie, uint32_t offset, uint32_t value)
{
    struct GiuliaRwAperture *ap = (struct GiuliaRwAperture *)cookie;
    if (!ap || !ap->base || !ap->writable || (offset & 3u) != 0u || ap->bytes < 4u || offset > ap->bytes - 4u) {
        return;
    }
#if defined(__aarch64__) && !defined(GICP_HOST_TEST)
    gicp_aarch64_mmio_write32(ap->base, offset, value);
#else
    *(volatile uint32_t *)(ap->base + (uintptr_t)offset) = value;
#endif
}

static void giulia_cam_cci_udelay(void *cookie, uint32_t us)
{
    (void)cookie;
    (void)giulia_media_rw_delay_us(NULL, us);
}

static void giulia_platform_cam_cci_probe_run(void)
{
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA CAM CCI: disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n");
        return;
    }
    struct GiuliaMediaRwCtx rw;
    struct gmsp_cam_power_lease pwr;
    givp_memzero(&rw, sizeof(rw));
    givp_memzero(&pwr, sizeof(pwr));
    const struct gmsp_live_io pwrIo = {
        &rw,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    int pwrRc = gmsp_cam_power_acquire(&pwrIo, &pwr);
    if (pwrRc != GMSP_OK) {
        IOLog("GIULIA CAM CCI: power_acquire_rc=%d restored=%u\n",
            pwrRc, (unsigned)(pwr.restore_failed ? 0u : 1u));
        giulia_media_rw_ctx_release(&rw);
        return;
    }

    static const uint32_t cci_cmd_rcgr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CMD_RCGR, GCCI_CAMCC_CCI1_CMD_RCGR, GCCI_CAMCC_CCI2_CMD_RCGR
    };
    static const uint32_t cci_cfg_rcgr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CFG_RCGR, GCCI_CAMCC_CCI1_CFG_RCGR, GCCI_CAMCC_CCI2_CFG_RCGR
    };
    static const uint32_t cci_cbcr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CBCR, GCCI_CAMCC_CCI1_CBCR, GCCI_CAMCC_CCI2_CBCR
    };
    unsigned restored_all = 1u;

    for (uint32_t ci = 0u; ci < GCCI_MAX_CTRL; ++ci) {
        uint32_t orig_cmd = 0u, orig_cfg = 0u, orig_cbcr = 0u, cur_cbcr = 0u;
        uint8_t chg_rcg = 0u;
        unsigned voted_cbcr = 0u;
        unsigned clk_on = 0u;
        struct gcci_probe_result pr;
        givp_memzero(&pr, sizeof(pr));
        int probeRc = GCCI_ERR_IO;

        if (gmsp_live_rd32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci], &orig_cbcr) == GMSP_OK &&
            gmsp_rcg2_enable_xo_if_off(&pwrIo, GMSP_SPACE_CAMCC,
                cci_cmd_rcgr[ci], cci_cfg_rcgr[ci],
                &orig_cmd, &orig_cfg, &chg_rcg, &pwr.writes_camcc) == GMSP_OK) {
            if (!gmsp_cbcr_is_on(orig_cbcr)) {
                if (gmsp_live_wr32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci],
                        orig_cbcr | GMSP_CBCR_CLK_ENABLE, &pwr.writes_camcc) == GMSP_OK) {
                    voted_cbcr = 1u;
                }
            }
            cur_cbcr = orig_cbcr;
            for (unsigned pi = 0u; pi < GMSP_LIVE_CLK_POLL_ITERS; ++pi) {
                if (gmsp_live_rd32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci], &cur_cbcr) != GMSP_OK) {
                    break;
                }
                if (gmsp_cbcr_is_on(cur_cbcr)) {
                    clk_on = 1u;
                    break;
                }
                gmsp_live_delay_us(&pwrIo, 10u);
            }
            if (clk_on) {
                struct GiuliaRwAperture ap;
                givp_memzero(&ap, sizeof(ap));
                if (giulia_rw_aperture_open(&ap, gcci_ctrl_phys_base(ci), GCCI_MMIO_SIZE, 1u) == 0) {
                    const struct gcci_io cio = {
                        &ap, giulia_cam_cci_rd32, giulia_cam_cci_wr32, giulia_cam_cci_udelay
                    };
                    probeRc = gcci_probe_controller(&cio, 5000u, &pr);
                    giulia_rw_aperture_close(&ap);
                }
            }
        }
        if (voted_cbcr) {
            if (gmsp_live_wr32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci],
                    orig_cbcr, &pwr.writes_camcc) != GMSP_OK) {
                restored_all = 0u;
            }
        }
        if (chg_rcg) {
            if (gmsp_rcg2_restore(&pwrIo, GMSP_SPACE_CAMCC,
                    cci_cmd_rcgr[ci], cci_cfg_rcgr[ci],
                    orig_cmd, orig_cfg, &pwr.writes_camcc) != GMSP_OK) {
                restored_all = 0u;
            }
        }
        IOLog("GIULIA CAM CCI: cci=%u base=0x%llx clk=%u cbcr=0x%x rc=%d hw_ver=0x%x rst_rc=%d rst_irq0=0x%x m0=0x%x m1=0x%x\n",
            (unsigned)ci, (unsigned long long)gcci_ctrl_phys_base(ci),
            clk_on, (unsigned)cur_cbcr, probeRc,
            (unsigned)pr.hw_version, (int)pr.reset_rc, (unsigned)pr.reset_irq0,
            (unsigned)pr.m0_status, (unsigned)pr.m1_status);
        IOSleep(20);
    }

    gmsp_cam_power_release(&pwrIo, &pwr);
    giulia_media_rw_ctx_release(&rw);
    IOLog("GIULIA CAM CCI: done wr(gcc=%u,camcc=%u) restored=%u\n",
        (unsigned)pwr.writes_gcc, (unsigned)pwr.writes_camcc,
        (unsigned)(restored_all && !pwr.restore_failed ? 1u : 0u));
}

static void giulia_platform_cam_sensor_probe_run(void)
{
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA CAM SENSOR_PROBE: disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n");
        return;
    }
    struct GiuliaMediaRwCtx rw;
    struct gmsp_cam_power_lease pwr;
    givp_memzero(&rw, sizeof(rw));
    givp_memzero(&pwr, sizeof(pwr));
    const struct gmsp_live_io pwrIo = {
        &rw,
        giulia_media_rw_read32,
        giulia_media_rw_write32,
        giulia_media_rw_delay_us
    };
    int pwrRc = gmsp_cam_power_acquire(&pwrIo, &pwr);
    if (pwrRc != GMSP_OK) {
        IOLog("GIULIA CAM SENSOR_PROBE: power_acquire_rc=%d restored=%u\n",
            pwrRc, (unsigned)(pwr.restore_failed ? 0u : 1u));
        giulia_media_rw_ctx_release(&rw);
        return;
    }

    static const uint32_t cci_cmd_rcgr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CMD_RCGR, GCCI_CAMCC_CCI1_CMD_RCGR, GCCI_CAMCC_CCI2_CMD_RCGR
    };
    static const uint32_t cci_cfg_rcgr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CFG_RCGR, GCCI_CAMCC_CCI1_CFG_RCGR, GCCI_CAMCC_CCI2_CFG_RCGR
    };
    static const uint32_t cci_cbcr[GCCI_MAX_CTRL] = {
        GCCI_CAMCC_CCI0_CBCR, GCCI_CAMCC_CCI1_CBCR, GCCI_CAMCC_CCI2_CBCR
    };
    unsigned restored_all = 1u;

    for (uint32_t ci = 0u; ci < 2u; ++ci) {
        uint32_t orig_cmd = 0u, orig_cfg = 0u, orig_cbcr = 0u, cur_cbcr = 0u;
        uint8_t chg_rcg = 0u;
        unsigned voted_cbcr = 0u;
        unsigned clk_on = 0u;

        if (gmsp_live_rd32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci], &orig_cbcr) == GMSP_OK &&
            gmsp_rcg2_enable_xo_if_off(&pwrIo, GMSP_SPACE_CAMCC,
                cci_cmd_rcgr[ci], cci_cfg_rcgr[ci],
                &orig_cmd, &orig_cfg, &chg_rcg, &pwr.writes_camcc) == GMSP_OK) {
            if (!gmsp_cbcr_is_on(orig_cbcr)) {
                if (gmsp_live_wr32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci],
                        orig_cbcr | GMSP_CBCR_CLK_ENABLE, &pwr.writes_camcc) == GMSP_OK) {
                    voted_cbcr = 1u;
                }
            }
            cur_cbcr = orig_cbcr;
            for (unsigned pi = 0u; pi < GMSP_LIVE_CLK_POLL_ITERS; ++pi) {
                if (gmsp_live_rd32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci], &cur_cbcr) != GMSP_OK) {
                    break;
                }
                if (gmsp_cbcr_is_on(cur_cbcr)) {
                    clk_on = 1u;
                    break;
                }
                gmsp_live_delay_us(&pwrIo, 10u);
            }
            if (clk_on) {
                struct GiuliaRwAperture ap;
                givp_memzero(&ap, sizeof(ap));
                if (giulia_rw_aperture_open(&ap, gcci_ctrl_phys_base(ci), GCCI_MMIO_SIZE, 1u) == 0) {
                    const struct gcci_io cio = {
                        &ap, giulia_cam_cci_rd32, giulia_cam_cci_wr32, giulia_cam_cci_udelay
                    };
                    struct gcci_probe_result cpr;
                    givp_memzero(&cpr, sizeof(cpr));
                    (void)gcci_probe_controller(&cio, 5000u, &cpr);
                    for (uint32_t si = 0u; si < GCAM_SENSOR_COUNT; ++si) {
                        const struct gcam_sensor_desc *s = gcam_sensor_get(si);
                        if (!s || s->bus_type != GCAM_BUS_TYPE_CCI || s->bus_index != ci) {
                            continue;
                        }
                        struct gcci_sensor_probe_res spr;
                        givp_memzero(&spr, sizeof(spr));
                        (void)gcci_probe_sensor_and_eeprom(&cio, s->cci_master,
                            s->sensor_sid7, s->chip_id_reg, s->eeprom_sid7,
                            5000u, &spr);
                        IOLog("GIULIA CAM SENSOR_PROBE: [%u] %s cci%u/m%u sid=0x%02x reg=0x%04x rc=%d id=0x%04x(exp=0x%04x) irq0=0x%x eep_sid=0x%02x eep_rc=%d eep=0x%04x eep_irq0=0x%x\n",
                            (unsigned)si, s->name, (unsigned)ci, (unsigned)s->cci_master,
                            (unsigned)s->sensor_sid7, (unsigned)s->chip_id_reg,
                            (int)spr.sensor_rc, (unsigned)spr.chip_id,
                            (unsigned)s->expected_chip_id, (unsigned)spr.irq0_sensor,
                            (unsigned)s->eeprom_sid7, (int)spr.eeprom_rc,
                            (unsigned)spr.eeprom_head, (unsigned)spr.irq0_eeprom);
                        IOSleep(20);
                    }
                    giulia_rw_aperture_close(&ap);
                }
            }
        }
        if (voted_cbcr) {
            if (gmsp_live_wr32(&pwrIo, GMSP_SPACE_CAMCC, cci_cbcr[ci],
                    orig_cbcr, &pwr.writes_camcc) != GMSP_OK) {
                restored_all = 0u;
            }
        }
        if (chg_rcg) {
            if (gmsp_rcg2_restore(&pwrIo, GMSP_SPACE_CAMCC,
                    cci_cmd_rcgr[ci], cci_cfg_rcgr[ci],
                    orig_cmd, orig_cfg, &pwr.writes_camcc) != GMSP_OK) {
                restored_all = 0u;
            }
        }
    }

    gmsp_cam_power_release(&pwrIo, &pwr);
    giulia_media_rw_ctx_release(&rw);
    IOLog("GIULIA CAM SENSOR_PROBE: done wr(gcc=%u,camcc=%u) restored=%u\n",
        (unsigned)pwr.writes_gcc, (unsigned)pwr.writes_camcc,
        (unsigned)(restored_all && !pwr.restore_failed ? 1u : 0u));
}

static void giulia_platform_cam_sensors_run(void)
{
    int validRc = gcam_validate_ace5_sensor_table();
    IOMemoryDescriptor *dbDesc = NULL;
    IOMemoryMap *dbMap = NULL;
    const void *dbPtr = NULL;
    size_t dbLen = 0u;
    uint32_t vrmHits = 0u;

    dbDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GCAM_CMD_DB_PHYS_ADDR,
        (IOByteCount)GCAM_CMD_DB_MAX_BYTES,
        kIODirectionIn);
    if (dbDesc) {
        dbMap = dbDesc->map(kIOMapReadOnly | kIOMapInhibitCache);
        if (dbMap) {
            dbPtr = (const void *)(uintptr_t)dbMap->getVirtualAddress();
            dbLen = (size_t)dbMap->getLength();
        }
    }

    IOLog("GIULIA CAM SENSORS: table_ok=%u count=%u cmd_db=%u (0x%x) writes=0\n",
        (unsigned)(validRc == 0 ? 1u : 0u),
        (unsigned)GCAM_SENSOR_COUNT,
        (unsigned)(dbPtr != NULL ? 1u : 0u),
        (unsigned)GCAM_CMD_DB_PHYS_ADDR);

    for (uint32_t i = 0u; i < GCAM_SENSOR_COUNT; ++i) {
        const struct gcam_sensor_desc *s = gcam_sensor_get(i);
        uint32_t aDig = 0u, aAna = 0u, aIo = 0u;
        int rDig = (dbPtr && s->vdig_vrm[0]) ? gcam_cmd_db_lookup_vrm(dbPtr, dbLen, s->vdig_vrm, &aDig) : -1;
        int rAna = (dbPtr && s->vana_vrm[0]) ? gcam_cmd_db_lookup_vrm(dbPtr, dbLen, s->vana_vrm, &aAna) : -1;
        int rIo  = (dbPtr && s->vio_vrm[0])  ? gcam_cmd_db_lookup_vrm(dbPtr, dbLen, s->vio_vrm,  &aIo)  : -1;
        if (rDig == 0) vrmHits++;
        if (rAna == 0) vrmHits++;
        if (rIo  == 0) vrmHits++;
        IOLog("GIULIA CAM SENSORS: [%u] %s (%s) bus=%u/%u/%u sid=0x%02x id=0x%04x@0x%04x gpio(mclk=%u,rst=%u) vrm(%s=0x%x,%s=0x%x,%s=0x%x) writes=0\n",
            (unsigned)i, s->name, s->role,
            (unsigned)s->bus_type, (unsigned)s->bus_index, (unsigned)s->cci_master,
            (unsigned)s->sensor_sid7, (unsigned)s->expected_chip_id, (unsigned)s->chip_id_reg,
            (unsigned)s->mclk_gpio, (unsigned)s->reset_gpio,
            s->vdig_vrm[0] ? s->vdig_vrm : "-", (unsigned)aDig,
            s->vana_vrm[0] ? s->vana_vrm : "-", (unsigned)aAna,
            s->vio_vrm[0]  ? s->vio_vrm  : "-", (unsigned)aIo);
    }

    if (dbMap) dbMap->release();
    if (dbDesc) dbDesc->release();
    IOLog("GIULIA CAM SENSORS: done vrm_hits=%u tz_gpios=0 writes=0\n", (unsigned)vrmHits);
}

static void giulia_platform_cam_worker(void *arg, wait_result_t)
{
    unsigned run_hfi = (unsigned)(uintptr_t)arg;
    IOSleep(40);
    giulia_platform_cam_pas_run_impl(run_hfi);
    __atomic_store_n(&platformCamWorkerBusy, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}
#endif

static void giulia_platform_cam_pas_launch(unsigned run_hfi)
{
    const char *mode = run_hfi ? "hfi" : "pas";
    if (!giulia_platform_media_probe_opted_in()) {
        IOLog("GIULIA CAM: %s disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0\n", mode);
        return;
    }
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
    if (__atomic_exchange_n(&platformCamWorkerBusy, 1u, __ATOMIC_ACQUIRE) != 0u) {
        IOLog("GIULIA CAM: %s busy=1 writes=0\n", mode);
        return;
    }
    thread_t th = THREAD_NULL;
    kern_return_t kr = kernel_thread_start(giulia_platform_cam_worker,
        (void *)(uintptr_t)run_hfi, &th);
    if (kr != KERN_SUCCESS) {
        __atomic_store_n(&platformCamWorkerBusy, 0u, __ATOMIC_RELEASE);
        IOLog("GIULIA CAM: %s failed=thread-start kr=%d writes=0\n", mode, (int)kr);
        return;
    }
    thread_deallocate(th);
    IOLog("GIULIA CAM: queued mode=%s\n", mode);
#else
    IOLog("GIULIA CAM: %s unavailable in host test mode writes=0\n", mode);
#endif
}

extern "C" int giulia_platform_terminal(const char *cmd)
{
    if (!cmd) {
        return 0;
    }
    int is_pas = !strcmp(cmd, "platform.pas.probe");
    int is_smem = !strcmp(cmd, "platform.smem.status");
    int is_media = !strcmp(cmd, "platform.media.status");
    int is_nfc = !strcmp(cmd, "platform.nfc.probe");
    int is_vpu = !strcmp(cmd, "platform.vpu.probe");
    int is_vpu_status = !strcmp(cmd, "platform.vpu.status");
    int is_vpu_pas = !strcmp(cmd, "platform.vpu.pas");
    int is_vpu_start = !strcmp(cmd, "platform.vpu.start");
    int is_vpu_h264 = !strcmp(cmd, "platform.vpu.h264");
    int is_vpu_h264_dec = !strcmp(cmd, "platform.vpu.h264_decode");
    int is_vpu_hevc_dec = !strcmp(cmd, "platform.vpu.hevc_decode");
    int is_cam = !strcmp(cmd, "platform.cam.probe");
    int is_cam_status = !strcmp(cmd, "platform.cam.status");
    int is_cam_pas = !strcmp(cmd, "platform.cam.pas");
    int is_cam_hfi = !strcmp(cmd, "platform.cam.hfi");
    int is_cam_cci = !strcmp(cmd, "platform.cam.cci_probe");
    int is_cam_sensors = !strcmp(cmd, "platform.cam.sensors");
    int is_cam_sensor_probe = !strcmp(cmd, "platform.cam.sensor_probe");
    if (!is_pas && !is_smem && !is_media && !is_nfc && !is_vpu &&
        !is_vpu_status && !is_vpu_pas && !is_vpu_start && !is_vpu_h264 &&
        !is_vpu_h264_dec && !is_vpu_hevc_dec && !is_cam && !is_cam_status &&
        !is_cam_pas && !is_cam_hfi && !is_cam_cci && !is_cam_sensors &&
        !is_cam_sensor_probe) {
        if (!strncmp(cmd, "platform.", 9)) {
            IOLog("GIULIA PLATFORM: rejected=invalid-command commands=platform.pas.probe,platform.smem.status,platform.media.status,platform.nfc.probe,platform.vpu.probe,platform.vpu.status,platform.vpu.pas,platform.vpu.start,platform.vpu.h264,platform.vpu.h264_decode,platform.vpu.hevc_decode,platform.cam.probe,platform.cam.status,platform.cam.pas,platform.cam.hfi,platform.cam.cci_probe,platform.cam.sensors,platform.cam.sensor_probe writes=0\n");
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
    } else if (is_media) {
        giulia_platform_media_status_run();
    } else if (is_nfc) {
        giulia_platform_nfc_probe_run();
    } else if (is_vpu) {
        giulia_platform_vpu_probe_run();
    } else if (is_vpu_status) {
        giulia_platform_vpu_status_run();
    } else if (is_vpu_pas) {
        giulia_platform_vpu_launch(0u);
    } else if (is_vpu_start) {
        giulia_platform_vpu_launch(1u);
    } else if (is_vpu_h264) {
        giulia_platform_vpu_launch(2u);
    } else if (is_vpu_h264_dec) {
        giulia_platform_vpu_launch(3u);
    } else if (is_vpu_hevc_dec) {
        giulia_platform_vpu_launch(4u);
    } else if (is_cam) {
        giulia_platform_cam_probe_run();
    } else if (is_cam_status) {
        giulia_platform_cam_status_run();
    } else if (is_cam_pas) {
        giulia_platform_cam_pas_launch(0u);
    } else if (is_cam_cci) {
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
        giulia_platform_cam_cci_probe_run();
#else
        IOLog("GIULIA CAM CCI: unavailable in host test mode writes=0\n");
#endif
    } else if (is_cam_sensors) {
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
        giulia_platform_cam_sensors_run();
#else
        IOLog("GIULIA CAM SENSORS: table_ok=%u count=%u writes=0\n",
            (unsigned)(gcam_validate_ace5_sensor_table() == 0 ? 1u : 0u),
            (unsigned)GCAM_SENSOR_COUNT);
#endif
    } else if (is_cam_sensor_probe) {
#if defined(KERNEL) && !defined(GIULIA_PLATFORM_TERMINAL_HOST_TEST)
        giulia_platform_cam_sensor_probe_run();
#else
        IOLog("GIULIA CAM SENSOR_PROBE: unavailable in host test mode writes=0\n");
#endif
    } else {
        giulia_platform_cam_pas_launch(1u);
    }
    __atomic_store_n(&platformTerminalBusy, 0u, __ATOMIC_RELEASE);
    return 1;
}
#endif /* KERNEL || GIULIA_PLATFORM_TERMINAL_HOST_TEST */
#endif
