/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Opt-in firmware validation, serialized audio runtime coordinator, and
 * double-gated native SM8650 ADSP PAS 36+1 bring-up provider.
 * Default boot (audio.status / audio.adsp.status) performs zero hardware writes.
 * Live PAS 36+1 execution (audio.adsp.start) requires giulia_audio=1,
 * giulia_debug=1, giulia_audio_adsp=1, and a digest-verified GAFWPK1 pack.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#if defined(KERNEL)
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#include <mach/mach_time.h>
#ifndef kIOUserClientClassKey
#define kIOUserClientClassKey "IOUserClientClass"
#endif
#endif
#include <mach-o/loader.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
#ifndef UINT16_C
#define UINT16_C(x) (x)
#endif
#ifndef UINT8_C
#define UINT8_C(x) (x)
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif
#ifndef UINT32_MAX
#define UINT32_MAX (~(uint32_t)0)
#endif
#include "giulia_audio_platform.h"
#include "giulia_audio_firmware_pin.h"
#include "giulia_audio_adsp_pas.h"
#include "giulia_audio_ssc_probe.h"
#include "giulia_audio_sia9177.h"
#include "giulia_audio_smmu.h"
#include "../common/giulia_sha256.h"

#ifndef GIULIA_PLATFORM_BROKER_ENABLED
#define GIULIA_PLATFORM_BROKER_ENABLED 1
#endif
#if GIULIA_PLATFORM_BROKER_ENABLED
#include "../platform/giulia_platform_resources.h"
#endif

extern "C" { extern unsigned long gPhysBase,gPhysSize,gVirtBase; }
static const struct ga_platform *audioPlatform;
static unsigned audioRequest,audioOnline,audioClosing;
static unsigned audioOwner,audioRegistering;

extern "C" int giulia_audio_platform_register(const struct ga_platform *p)
{
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(gpr_global_initialize()!=GPR_OK)return 0;
#endif
    if(!p || p->abi!=GA_PLATFORM_ABI || p->bytes!=sizeof(*p) || !gar_ops_valid(&p->ops) ||
       !p->sipa || !p->sipa_bytes || p->sipa_bytes>GSIPA_MAX_BLOB)return 0;
    /* Serialize registration so duplicate callers cannot acquire or release
     * another registration's broker membership for the same pointer. */
    unsigned idle=0;
    if(!__atomic_compare_exchange_n(&audioRegistering,&idle,1u,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return 0;
    if(__atomic_load_n(&audioPlatform,__ATOMIC_ACQUIRE)) {
        __atomic_store_n(&audioRegistering,0u,__ATOMIC_RELEASE);return 0;
    }
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(!gpr_global_legacy_ipcc_claim(2u,p)) {
        __atomic_store_n(&audioRegistering,0u,__ATOMIC_RELEASE);return 0;
    }
#endif
    const struct ga_platform *expected=NULL;
    int published=__atomic_compare_exchange_n(&audioPlatform,&expected,p,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(!published && expected!=p)(void)gpr_global_legacy_ipcc_release(2u,p);
#endif
    /* The provider and this host membership remain pinned until reboot. */
    __atomic_store_n(&audioRegistering,0u,__ATOMIC_RELEASE);return published;
}
extern "C" int giulia_audio_runtime_command(const char *command)
{
    if(!command)return 0;
    unsigned request=!strcmp(command,"audio.status")?1u:!strcmp(command,"audio.preflight")?2u:
        !strcmp(command,"audio.start")?3u:!strcmp(command,"audio.stop")?4u:
        !strcmp(command,"audio.test")?5u:!strcmp(command,"audio.adsp.status")?6u:
        !strcmp(command,"audio.adsp.start")?7u:!strcmp(command,"audio.adsp.stop")?8u:
        !strcmp(command,"audio.adsp.spf")?9u:!strcmp(command,"audio.adsp.tone")?10u:
        !strcmp(command,"audio.adsp.chime")?11u:!strcmp(command,"audio.adsp.bridge")?12u:
        !strcmp(command,"audio.adsp.bridge_stop")?13u:
        !strcmp(command,"audio.adsp.sensors")?14u:0u;
    if(!request)return 0;
    int debug=0;PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    int adspOpt=0;PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    unsigned online=__atomic_load_n(&audioOnline,__ATOMIC_ACQUIRE);
    unsigned closing=__atomic_load_n(&audioClosing,__ATOMIC_ACQUIRE);
    if(request==6u) {
        unsigned expected=0u;
        if(!online || closing) {
            IOLog("GIULIA AUDIO ADSP: stage=disabled rc=0 opt_in=%u debug=%u fw_ok=0 reason=audio-service-offline writes=0\n",
                (unsigned)(adspOpt==1),(unsigned)(debug==1));
            return 1;
        }
        if(!__atomic_compare_exchange_n(&audioRequest,&expected,request,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            IOLog("GIULIA AUDIO ADSP: command=%s busy=1 writes=0\n",command);
        return 1;
    }
    if(request>=7u && request<=14u) {
        unsigned expected=0u;
        if(!online || closing || debug!=1 || adspOpt!=1 ||
           !__atomic_compare_exchange_n(&audioRequest,&expected,request,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            IOLog("GIULIA AUDIO ADSP: command=%s rejected=requires-giulia_audio-1-giulia_debug-1-giulia_audio_adsp-1-and-verified-GAFWPK1 debug=%d opt_in=%d online=%u writes=0\n",
                command,debug,adspOpt,online);
        }
        return 1;
    }
    unsigned expected=0u;
    if(!online || closing || (request>=3u && debug!=1) ||
       !__atomic_compare_exchange_n(&audioRequest,&expected,request,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        IOLog("GIULIA AUDIO: command=%s rejected=offline-busy-or-debug-disabled playback=0\n",command);
    return 1;
}

#if defined(KERNEL)
struct gaap_kernel_ro_smem_ctx {
    uintptr_t base;
    uint32_t bytes;
};

struct gaap_kernel_ro_ipcc_ctx {
    uintptr_t ipcc_base;
    uintptr_t hwl_base;
};

struct gaap_kernel_qmp_ctx {
    uintptr_t ram;
    uintptr_t ipcc;
    uint64_t epoch;
#if GIULIA_PLATFORM_BROKER_ENABLED
    struct gpr_token qmp_token;
    struct gpr_token ipcc_token;
#endif
    unsigned qmp_claimed;
    unsigned ipcc_claimed;
};

static int gaap_kernel_ro_smem_read(void *cookie, uint32_t offset, void *dst, uint32_t bytes)
{
    const struct gaap_kernel_ro_smem_ctx *ctx = (const struct gaap_kernel_ro_smem_ctx *)cookie;
    if (!ctx || !ctx->base || !dst || offset > ctx->bytes || bytes > ctx->bytes - offset) {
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
#if defined(__aarch64__)
        uint32_t word = gaap_aarch64_mmio_read32(ctx->base, aligned);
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

static void gaap_kernel_ro_barrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#endif
}

static int gaap_kernel_ro_ipcc_read32(void *cookie, uint32_t offset, uint32_t *val)
{
    const struct gaap_kernel_ro_ipcc_ctx *ctx = (const struct gaap_kernel_ro_ipcc_ctx *)cookie;
    if (!ctx || !ctx->ipcc_base || !val || (offset & 3u) != 0u || offset >= GSPP_IPCC_MPROC_BYTES) {
        return -1;
    }
#if defined(__aarch64__)
    *val = gaap_aarch64_mmio_read32(ctx->ipcc_base, offset);
#else
    *val = *(const volatile uint32_t *)(ctx->ipcc_base + (uintptr_t)offset);
#endif
    return 0;
}

static int gaap_kernel_ro_hwl_read32(void *cookie, uint32_t *val)
{
    const struct gaap_kernel_ro_ipcc_ctx *ctx = (const struct gaap_kernel_ro_ipcc_ctx *)cookie;
    if (!ctx || !ctx->hwl_base || !val) {
        return -1;
    }
#if defined(__aarch64__)
    *val = gaap_aarch64_mmio_read32(ctx->hwl_base, 0u);
#else
    *val = *(const volatile uint32_t *)(ctx->hwl_base);
#endif
    return 0;
}

static uint32_t gaap_qmp_read32(void *cookie, uint32_t off)
{
    const struct gaap_kernel_qmp_ctx *c = (const struct gaap_kernel_qmp_ctx *)cookie;
#if defined(__aarch64__)
    return gaap_aarch64_mmio_read32(c->ram, off);
#else
    return *(const volatile uint32_t *)(c->ram + (uintptr_t)off);
#endif
}

static void gaap_qmp_write32(void *cookie, uint32_t off, uint32_t v)
{
    const struct gaap_kernel_qmp_ctx *c = (const struct gaap_kernel_qmp_ctx *)cookie;
#if defined(__aarch64__)
    gaap_aarch64_mmio_write32(c->ram, off, v);
#else
    *(volatile uint32_t *)(c->ram + (uintptr_t)off) = v;
#endif
}

static void gaap_qmp_barrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static void gaap_qmp_kick(void *cookie)
{
    const struct gaap_kernel_qmp_ctx *c = (const struct gaap_kernel_qmp_ctx *)cookie;
#if defined(__aarch64__)
    gaap_aarch64_mmio_write32(c->ipcc, 0x0cu, QPT_DOORBELL_VALUE);
#else
    *(volatile uint32_t *)(c->ipcc + 0x0cu) = QPT_DOORBELL_VALUE;
#endif
}

static uint64_t gaap_qmp_now_us(void *cookie)
{
    (void)cookie;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

static void gaap_qmp_delay_us(void *cookie, unsigned us)
{
    (void)cookie;
    if (us >= 1000u) {
        IOSleep(us / 1000u);
    } else {
        IODelay(us);
    }
}

static int gaap_qmp_claim(void *cookie, const void *lease)
{
    struct gaap_kernel_qmp_ctx *c = (struct gaap_kernel_qmp_ctx *)cookie;
    (void)lease;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if (gpr_global_initialize() != GPR_OK) {
        return 0;
    }
    if (gpr_global_open_epoch(c, c->epoch) != GPR_OK) {
        return 0;
    }
    const struct gpr_key ipcc_key = { GPR_IPCC, GPR_IPCC_MPROC_DOMAIN, 0u, 0u,
                                      UINT64_C(0x406000), UINT64_C(0x1000) };
    const struct gpr_key qmp_key  = { GPR_QMP, 0u, 0u, 0u,
                                      (uint64_t)QPT_MSGRAM_PA, (uint64_t)QPT_MSGRAM_BYTES };
    if (gpr_global_claim(&ipcc_key, c, c->epoch, GPR_IPCC_SHARED_ROUTE, 0ULL, &c->ipcc_token) != GPR_OK) {
        (void)gpr_global_retire_epoch(c, c->epoch);
        return 0;
    }
    c->ipcc_claimed = 1u;
    if (gpr_global_claim(&qmp_key, c, c->epoch, 0u, 0ULL, &c->qmp_token) != GPR_OK) {
        (void)gpr_global_release(&c->ipcc_token, c, c->epoch);
        c->ipcc_claimed = 0u;
        (void)gpr_global_retire_epoch(c, c->epoch);
        return 0;
    }
    c->qmp_claimed = 1u;
    return 1;
#else
    c->qmp_claimed = 1u;
    return 1;
#endif
}

static int gaap_qmp_owns(void *cookie, const void *lease)
{
    const struct gaap_kernel_qmp_ctx *c = (const struct gaap_kernel_qmp_ctx *)cookie;
    (void)lease;
#if GIULIA_PLATFORM_BROKER_ENABLED
    return c->qmp_claimed && c->ipcc_claimed &&
           gpr_global_owns(&c->qmp_token, c, c->epoch) &&
           gpr_global_owns(&c->ipcc_token, c, c->epoch);
#else
    return c->qmp_claimed != 0u;
#endif
}

static void gaap_qmp_release(void *cookie, const void *lease)
{
    struct gaap_kernel_qmp_ctx *c = (struct gaap_kernel_qmp_ctx *)cookie;
    (void)lease;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if (c->qmp_claimed) {
        (void)gpr_global_release(&c->qmp_token, c, c->epoch);
        c->qmp_claimed = 0u;
    }
    if (c->ipcc_claimed) {
        (void)gpr_global_release(&c->ipcc_token, c, c->epoch);
        c->ipcc_claimed = 0u;
    }
    (void)gpr_global_retire_epoch(c, c->epoch);
#else
    c->qmp_claimed = 0u;
#endif
}

struct gaap_kernel_amp_ctx {
    IOMemoryDescriptor *gccDesc;
    IOMemoryMap *gccMap;
    IOMemoryDescriptor *i2c4Desc;
    IOMemoryMap *i2c4Map;
    IOMemoryDescriptor *pinDesc[4];
    IOMemoryMap *pinMap[4];
    struct gsia9177_i2c4_session session;
    bool mapped;
};

static int gaap_kernel_amp_pin_slot(unsigned gpio)
{
    if (!gaap_gpio_allowed(gpio)) {
        return -1;
    }
    if (gpio == GSIA9177_GPIO_SDA)       return 0;
    if (gpio == GSIA9177_GPIO_SCL)       return 1;
    if (gpio == GSIA9177_GPIO_RST_LEFT)  return 2;
    if (gpio == GSIA9177_GPIO_RST_RIGHT) return 3;
    return -1;
}

static int gaap_kernel_amp_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *val)
{
    struct gaap_kernel_amp_ctx *c = (struct gaap_kernel_amp_ctx *)cookie;
    if (!c || !c->mapped || !val || (offset & 3u) != 0u) {
        return GSIA9177_EINVAL;
    }
    if (space == GSIA9177_SPACE_GCC) {
        if (offset >= GSIA9177_GCC_SIZE || !c->gccMap || !c->gccMap->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->gccMap->getVirtualAddress();
#if defined(__aarch64__)
        *val = gaap_aarch64_mmio_read32(base, offset);
#else
        *val = *(const volatile uint32_t *)(base + (uintptr_t)offset);
#endif
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        if (offset >= GSIA9177_I2C4_SIZE || !c->i2c4Map || !c->i2c4Map->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->i2c4Map->getVirtualAddress();
#if defined(__aarch64__)
        *val = gaap_aarch64_mmio_read32(base, offset);
#else
        *val = *(const volatile uint32_t *)(base + (uintptr_t)offset);
#endif
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        int slot = gaap_kernel_amp_pin_slot(gpio);
        if (slot < 0 || (pin_off != GSIA9177_TLMM_CFG_OFF && pin_off != GSIA9177_TLMM_IO_OFF) ||
            !c->pinMap[slot] || !c->pinMap[slot]->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->pinMap[slot]->getVirtualAddress();
#if defined(__aarch64__)
        *val = gaap_aarch64_mmio_read32(base, pin_off);
#else
        *val = *(const volatile uint32_t *)(base + (uintptr_t)pin_off);
#endif
        return GSIA9177_OK;
    }
    return GSIA9177_EINVAL;
}

static int gaap_kernel_amp_write32(void *cookie, unsigned space, uint32_t offset, uint32_t val)
{
    struct gaap_kernel_amp_ctx *c = (struct gaap_kernel_amp_ctx *)cookie;
    if (!c || !c->mapped || (offset & 3u) != 0u) {
        return GSIA9177_EINVAL;
    }
    if (space == GSIA9177_SPACE_GCC) {
        if ((offset != GSIA9177_GCC_APCS_VOTE1 &&
             offset != GSIA9177_GCC_I2C_S7_CMD_RCGR &&
             offset != GSIA9177_GCC_I2C_S7_CFG_RCGR) ||
            !c->gccMap || !c->gccMap->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->gccMap->getVirtualAddress();
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, offset, val);
#else
        *(volatile uint32_t *)(base + (uintptr_t)offset) = val;
#endif
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        if (offset >= GSIA9177_I2C4_SIZE || !c->i2c4Map || !c->i2c4Map->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->i2c4Map->getVirtualAddress();
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, offset, val);
#else
        *(volatile uint32_t *)(base + (uintptr_t)offset) = val;
#endif
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        int slot = gaap_kernel_amp_pin_slot(gpio);
        if (slot < 0 || (pin_off != GSIA9177_TLMM_CFG_OFF && pin_off != GSIA9177_TLMM_IO_OFF) ||
            !c->pinMap[slot] || !c->pinMap[slot]->getVirtualAddress()) {
            return GSIA9177_EINVAL;
        }
        uintptr_t base = (uintptr_t)c->pinMap[slot]->getVirtualAddress();
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, pin_off, val);
#else
        *(volatile uint32_t *)(base + (uintptr_t)pin_off) = val;
#endif
        return GSIA9177_OK;
    }
    return GSIA9177_EINVAL;
}

static int gaap_kernel_amp_delay_us(void *cookie, uint32_t us)
{
    (void)cookie;
    if (us > GSIA9177_LIVE_MAX_TIMEOUT_US) {
        us = GSIA9177_LIVE_MAX_TIMEOUT_US;
    }
    if (us >= 1000u) {
        IOSleep(us / 1000u);
    } else {
        IODelay(us);
    }
    return GSIA9177_OK;
}

static void gaap_kernel_amp_unmap(struct gaap_kernel_amp_ctx *c)
{
    if (!c) {
        return;
    }
    for (unsigned i = 0u; i < 4u; i++) {
        OSSafeReleaseNULL(c->pinMap[i]);
        OSSafeReleaseNULL(c->pinDesc[i]);
    }
    OSSafeReleaseNULL(c->i2c4Map);
    OSSafeReleaseNULL(c->i2c4Desc);
    OSSafeReleaseNULL(c->gccMap);
    OSSafeReleaseNULL(c->gccDesc);
    c->mapped = false;
}

static bool gaap_kernel_amp_map(struct gaap_kernel_amp_ctx *c)
{
    static const unsigned gpios[4] = {
        GSIA9177_GPIO_SDA, GSIA9177_GPIO_SCL,
        GSIA9177_GPIO_RST_LEFT, GSIA9177_GPIO_RST_RIGHT
    };
    if (!c) {
        return false;
    }
    if (c->mapped) {
        return true;
    }
    c->gccDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GSIA9177_GCC_PHYS, (IOByteCount)GSIA9177_GCC_SIZE, kIODirectionInOut);
    c->gccMap = c->gccDesc ? c->gccDesc->map(kIOMapInhibitCache) : NULL;
    c->i2c4Desc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GSIA9177_I2C4_PHYS, (IOByteCount)GSIA9177_I2C4_SIZE, kIODirectionInOut);
    c->i2c4Map = c->i2c4Desc ? c->i2c4Desc->map(kIOMapInhibitCache) : NULL;
    if (!c->gccMap || !c->gccMap->getVirtualAddress() ||
        !c->i2c4Map || !c->i2c4Map->getVirtualAddress()) {
        gaap_kernel_amp_unmap(c);
        return false;
    }
    for (unsigned i = 0u; i < 4u; i++) {
        if (!gaap_gpio_allowed(gpios[i])) {
            gaap_kernel_amp_unmap(c);
            return false;
        }
        uint64_t pa = GSIA9177_TLMM_PHYS + (uint64_t)gpios[i] * (uint64_t)GSIA9177_TLMM_STRIDE;
        c->pinDesc[i] = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)pa, (IOByteCount)GSIA9177_TLMM_STRIDE, kIODirectionInOut);
        c->pinMap[i] = c->pinDesc[i] ? c->pinDesc[i]->map(kIOMapInhibitCache) : NULL;
        if (!c->pinMap[i] || !c->pinMap[i]->getVirtualAddress()) {
            gaap_kernel_amp_unmap(c);
            return false;
        }
    }
    c->mapped = true;
    return true;
}

struct gaap_kernel_smmu_ctx {
    IOMemoryDescriptor *smmuDesc;
    IOMemoryMap *smmuMap;
    IOBufferMemoryDescriptor *tableMem;
    struct gasm_state state;
    uint64_t epoch;
#if GIULIA_PLATFORM_BROKER_ENABLED
    struct gpr_token streamTok[GASM_STREAM_COUNT];
    uint8_t streamClaimed[GASM_STREAM_COUNT];
#endif
    bool mapped;
};

static uint32_t gaap_smmu_read32(void *cookie, uint32_t offset)
{
    const struct gaap_kernel_smmu_ctx *c = (const struct gaap_kernel_smmu_ctx *)cookie;
    if (!c || !c->smmuMap || c->smmuMap->getVirtualAddress() == 0 ||
        (offset & 3u) != 0u || offset >= GASM_SMMU_BYTES) {
        return 0xffffffffu;
    }
    uintptr_t base = (uintptr_t)c->smmuMap->getVirtualAddress();
#if defined(__aarch64__)
    return gaap_aarch64_mmio_read32(base, offset);
#else
    return *(const volatile uint32_t *)(base + (uintptr_t)offset);
#endif
}

static void gaap_smmu_write32(void *cookie, uint32_t offset, uint32_t val)
{
    const struct gaap_kernel_smmu_ctx *c = (const struct gaap_kernel_smmu_ctx *)cookie;
    if (!c || !c->smmuMap || c->smmuMap->getVirtualAddress() == 0 ||
        (offset & 3u) != 0u || offset >= GASM_SMMU_BYTES) {
        return;
    }
    uintptr_t base = (uintptr_t)c->smmuMap->getVirtualAddress();
#if defined(__aarch64__)
    gaap_aarch64_mmio_write32(base, offset, val);
#else
    *(volatile uint32_t *)(base + (uintptr_t)offset) = val;
#endif
}

static void gaap_smmu_delay_us(void *cookie, uint32_t us)
{
    (void)gaap_kernel_amp_delay_us(cookie, us);
}

static void gaap_smmu_clean(void *cookie, void *va, size_t bytes)
{
    (void)cookie;
#if defined(__aarch64__)
    (void)gaap_aarch64_cache_clean(va, bytes);
#else
    (void)va;
    (void)bytes;
#endif
}

static void gaap_smmu_release_broker(struct gaap_kernel_smmu_ctx *c)
{
    if (!c) {
        return;
    }
#if GIULIA_PLATFORM_BROKER_ENABLED
    for (unsigned k = GASM_STREAM_COUNT; k > 0u; k--) {
        unsigned idx = k - 1u;
        if (c->streamClaimed[idx]) {
            (void)gpr_global_release(&c->streamTok[idx], c, c->epoch);
            c->streamClaimed[idx] = 0u;
        }
    }
    if (c->epoch != 0ULL) {
        (void)gpr_global_retire_epoch(c, c->epoch);
        c->epoch = 0ULL;
    }
#else
    c->epoch = 0ULL;
#endif
}

static void gaap_smmu_release_resources(struct gaap_kernel_smmu_ctx *c)
{
    if (!c || c->state.changed || c->state.quarantined) {
        return;
    }
    OSSafeReleaseNULL(c->tableMem);
    OSSafeReleaseNULL(c->smmuMap);
    OSSafeReleaseNULL(c->smmuDesc);
    c->mapped = false;
    gaap_smmu_release_broker(c);
}
#endif /* KERNEL */

class GiuliaAudio : public IOService {
    OSDeclareDefaultStructors(GiuliaAudio)
    IOLock *lock;
    IOMemoryDescriptor *firmwareMemory;
    IOMemoryMap *firmwareMap;
    struct gar_state *runtime;
    struct gaap_state *adspPas;
    uint64_t firmwarePhysical;
#if defined(KERNEL)
    IOBufferMemoryDescriptor *adspMetaMem[GAB_IMAGES];
    IOBufferMemoryDescriptor *adspToneDmaMem;
    IOBufferMemoryDescriptor *adspBridgeRingMem;
    struct gaap_stream_session *adspStream;
    void *adspBridgeOwner;
    bool adspBridgeActive;
    bool adspBridgeSilentHalfTick;
    IOMemoryDescriptor *adspSmemDesc;
    IOMemoryMap *adspSmemMap;
    IOMemoryDescriptor *adspIpccDesc;
    IOMemoryMap *adspIpccMap;
    IOMemoryDescriptor *adspHwlDesc;
    IOMemoryMap *adspHwlMap;
    struct gaap_kernel_qmp_ctx adspQmpCtx;
    struct gaap_kernel_amp_ctx adspAmpCtx;
    struct gaap_kernel_smmu_ctx adspSmmuCtx;
    IOMemoryDescriptor *adspI2sPinDesc[4];
    IOMemoryMap *adspI2sPinMap[4];
    uint32_t adspI2sOrigCfg[4];
    bool adspI2sPinsActive;
    uint64_t qmpEpoch;
    uint64_t smmuEpoch;
    bool adspIpccBrokerClaimed;
#endif
    bool stopping,workerRunning,pinned,terminalOwner,firmwareVerified;
    size_t packBytes;
    const void *pack;
    static void worker(void *,wait_result_t);
    bool loadFirmware();
    void report();
    void run(unsigned);
    void reportAdspStatus();
    void runAdspStart();
    void runAdspStop();
    void runAdspSpf();
    void runAdspTone();
    void runAdspChime();
    void runAdspBridgeStart();
    void runAdspBridgeStop();
    void runAdspSensors();
#if defined(KERNEL)
    bool ensureBridgeRingAllocatedLocked();
    uint32_t bridgeFlagsLocked() const;
    void syncBridgeRingHeaderLocked();
    int bridgeStartLocked(void *owner,uint32_t gainPct,uint32_t channelMask);
    int bridgeStopLocked();
    void pumpAdspBridgeLocked();
    static int ucGetInfoCb(void *,struct gast_uc_info_rsp *);
    static int ucStreamStartCb(void *,uint32_t,uint32_t);
    static int ucStreamStopCb(void *);
    static int ucSetVolumeCb(void *,uint32_t,uint32_t);
    static int ucPushPcmCb(void *,const uint8_t *,uint32_t,uint32_t,struct gast_uc_push_rsp *);
    static int ucGetStatsCb(void *,struct gast_uc_stats_rsp *);
    void fillAdspMemmap(struct gaap_memmap *);
    bool ensureAdspMmioMapped();
    void releaseAdspMmio();
    static int adspVerifyPack(void *,const void *,size_t);
    static int adspSmcCall(void *,struct ggs_regs *);
    static int adspDelayMs(void *,unsigned);
    static int adspDelayUs(void *,unsigned);
    static int adspMetaAlloc(void *,unsigned,const void *,size_t,uint64_t *);
    static void adspMetaFree(void *,unsigned);
    static int adspCarveoutWrite(void *,uint64_t,const void *,size_t);
    static volatile uint8_t *adspSmemMapFn(void *,uint64_t,size_t);
    static void adspSmemUnmapFn(void *,volatile uint8_t *,size_t);
    static int adspMmioRead32(void *,uint64_t,uint32_t *);
    static int adspMmioWrite32(void *,uint64_t,uint32_t);
    static void adspBarrier(void *);
    static int adspAopLoadState(void *,unsigned);
    static void adspCheckpoint(void *,const char *,uint32_t,uint32_t);
    static int adspToneDmaAlloc(void *,size_t,uint8_t **,uint64_t *);
    static void adspToneDmaFree(void *);
    static int adspToneDmaClean(void *,const void *,size_t);
    static int adspToneSmmuMap(void *,uint64_t,size_t,uint64_t *,uint32_t *,uint32_t *);
    static int adspToneSmmuUnmap(void *,uint32_t *,uint64_t *);
    static int adspToneAmpOpen(void *);
    static int adspToneAmpClose(void *);
    static int adspToneI2sPinsSet(void *,unsigned);
    static int adspToneAmpRead16(void *,uint8_t,uint8_t,uint16_t *);
    static int adspToneAmpWrite16(void *,uint8_t,uint8_t,uint16_t);
    static int adspToneAmpSetReset(void *,unsigned,unsigned);
    static int adspToneAmpDelayUs(void *,uint32_t);
    struct gaap_ops adspOps();
    struct gaap_tone_ops adspToneOps();
#endif
public:
    bool init(OSDictionary *dictionary=NULL) override;
    bool start(IOService *) override;
    void stop(IOService *) override;
    void free() override;
#if defined(KERNEL)
    using IOService::newUserClient;
    IOReturn newUserClient(task_t owningTask,void *securityID,UInt32 type,
                           IOUserClient **handler) override;
    IOReturn ucCopyRingMemory(IOMemoryDescriptor **memoryOut);
    int ucDispatch(void *clientOwner,uint32_t selector,const void *inBuf,size_t inLen,
                   void *outBuf,size_t outCap,size_t *outLen);
    void ucDetach(void *clientOwner);
#endif
};
OSDefineMetaClassAndStructors(GiuliaAudio,IOService)

bool GiuliaAudio::init(OSDictionary *d)
{
    lock=NULL;firmwareMemory=NULL;firmwareMap=NULL;runtime=NULL;adspPas=NULL;
    firmwarePhysical=0ULL;pack=NULL;packBytes=0u;
#if defined(KERNEL)
    adspMetaMem[0]=NULL;adspMetaMem[1]=NULL;adspToneDmaMem=NULL;
    adspBridgeRingMem=NULL;adspStream=NULL;adspBridgeOwner=NULL;
    adspBridgeActive=false;adspBridgeSilentHalfTick=false;
    adspSmemDesc=NULL;adspSmemMap=NULL;
    adspIpccDesc=NULL;adspIpccMap=NULL;
    adspHwlDesc=NULL;adspHwlMap=NULL;
    bzero(&adspQmpCtx,sizeof(adspQmpCtx));
    bzero(&adspAmpCtx,sizeof(adspAmpCtx));
    bzero(&adspSmmuCtx,sizeof(adspSmmuCtx));
    for(unsigned i=0u;i<4u;i++){adspI2sPinDesc[i]=NULL;adspI2sPinMap[i]=NULL;adspI2sOrigCfg[i]=0u;}
    adspI2sPinsActive=false;
    qmpEpoch=1ULL;smmuEpoch=1ULL;adspIpccBrokerClaimed=false;
#endif
    stopping=workerRunning=pinned=terminalOwner=firmwareVerified=false;
    if(!IOService::init(d))return false;
    lock=IOLockAlloc();
    runtime=(struct gar_state *)IOMalloc(sizeof(*runtime));
    adspPas=(struct gaap_state *)IOMalloc(sizeof(*adspPas));
    if(runtime)bzero(runtime,sizeof(*runtime));
    if(adspPas)bzero(adspPas,sizeof(*adspPas));
    return lock && runtime && adspPas;
}
bool GiuliaAudio::loadFirmware()
{
    const struct mach_header_64 *h=&_mh_execute_header;
    if(h->magic!=MH_MAGIC_64 || !h->ncmds || h->ncmds>128 || h->sizeofcmds>0x10000)return false;
    const uint8_t *p=(const uint8_t *)(h+1);size_t left=h->sizeofcmds;
    struct segment_command_64 found={};bool have=false;
    for(unsigned i=0;i<h->ncmds;i++) {
        struct load_command c;
        if(left<sizeof(c))return false;
        memcpy(&c,p,sizeof(c));
        if(c.cmdsize<8 || (c.cmdsize&7) || c.cmdsize>left)return false;
        if(c.cmd==LC_SEGMENT_64) {
            if(c.cmdsize<sizeof(found))return false;
            struct segment_command_64 s;memcpy(&s,p,sizeof(s));
            if(!strncmp(s.segname,"__AUDIO_FW",16)) {
                if(have || c.cmdsize!=sizeof(s) || s.nsects || s.flags || s.maxprot!=1 || s.initprot!=1)return false;
                found=s;have=true;
            }
        }
        p+=c.cmdsize;left-=c.cmdsize;
    }
    if(left || !have || found.filesize!=GA_FIRMWARE_PACK_BYTES || found.vmsize<found.filesize ||
       found.vmaddr<gVirtBase || found.vmaddr-gVirtBase>gPhysSize ||
       found.vmsize>gPhysSize-(found.vmaddr-gVirtBase) || gPhysBase>UINT64_MAX-(found.vmaddr-gVirtBase))return false;
    uint64_t physical=gPhysBase+found.vmaddr-gVirtBase;
    firmwareMemory=IOMemoryDescriptor::withPhysicalAddress(physical,found.filesize,kIODirectionIn);
    firmwareMap=firmwareMemory?firmwareMemory->map(kIOMapReadOnly|kIOMapCopybackCache):NULL;
    if(!firmwareMap)return false;
    firmwarePhysical=physical;
    pack=(const void *)firmwareMap->getVirtualAddress();packBytes=(size_t)found.filesize;
    unsigned char digest[32];gwh_sha256(pack,packBytes,digest);
    struct gab_plan *plan=(struct gab_plan *)IOMalloc(sizeof(*plan));
    if(!plan)return false;
    int error=gab_validate(pack,packBytes,plan);IOFree(plan,sizeof(*plan));
    if(error || !gwh_equal(digest,ga_firmware_pack_sha256))return false;
    firmwareVerified=true;
    IOLog("GIULIA AUDIO: firmware pack mapped read-only and digest verified\n");return true;
}

#if defined(KERNEL)
void GiuliaAudio::fillAdspMemmap(struct gaap_memmap *mm)
{
    gaap_zero(mm, sizeof(*mm));
    mm->xnu_ram_base = (uint64_t)gPhysBase;
    mm->xnu_ram_bytes = (uint64_t)gPhysSize;
    if (PE_state.video.v_baseAddr != 0 &&
        PE_state.video.v_baseAddr < UINT64_C(0x100000000) &&
        PE_state.video.v_height != 0 && PE_state.video.v_rowBytes != 0) {
        mm->fb_base = (uint64_t)PE_state.video.v_baseAddr;
        mm->fb_bytes = (uint64_t)PE_state.video.v_height * (uint64_t)PE_state.video.v_rowBytes;
    }
    if (firmwarePhysical != 0ULL && packBytes != 0u) {
        mm->extra[0].phys = firmwarePhysical;
        mm->extra[0].bytes = (uint64_t)packBytes;
        mm->extra_count = 1u;
    }
}

bool GiuliaAudio::ensureAdspMmioMapped()
{
    if (!adspIpccDesc) {
        adspIpccDesc = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GAAP_IPCC_MPROC_PHYS, (IOByteCount)GSPP_IPCC_MPROC_BYTES,
            kIODirectionInOut);
        adspIpccMap = adspIpccDesc ? adspIpccDesc->map(kIOMapInhibitCache) : NULL;
    }
    if (!adspHwlDesc) {
        adspHwlDesc = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GAAP_MUTEX_PHYS, (IOByteCount)0x1000u, kIODirectionInOut);
        adspHwlMap = adspHwlDesc ? adspHwlDesc->map(kIOMapInhibitCache) : NULL;
    }
    if (!adspIpccMap || adspIpccMap->getVirtualAddress() == 0 ||
        !adspHwlMap || adspHwlMap->getVirtualAddress() == 0) {
        releaseAdspMmio();
        return false;
    }
    return true;
}

void GiuliaAudio::releaseAdspMmio()
{
    OSSafeReleaseNULL(adspHwlMap);
    OSSafeReleaseNULL(adspHwlDesc);
    OSSafeReleaseNULL(adspIpccMap);
    OSSafeReleaseNULL(adspIpccDesc);
}

int GiuliaAudio::adspVerifyPack(void *cookie, const void *data, size_t bytes)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !s->firmwareVerified || !data || data != s->pack || bytes != GA_FIRMWARE_PACK_BYTES) {
        return 0;
    }
    unsigned char digest[32];
    gwh_sha256(data, bytes, digest);
    return gwh_equal(digest, ga_firmware_pack_sha256) ? 1 : 0;
}

int GiuliaAudio::adspSmcCall(void *cookie, struct ggs_regs *regs)
{
    (void)cookie;
#if defined(__aarch64__)
    return ggs_aarch64_call(NULL, regs);
#else
    (void)regs;
    return -1;
#endif
}

int GiuliaAudio::adspDelayMs(void *cookie, unsigned ms)
{
    (void)cookie;
    IOSleep(ms);
    return 0;
}

int GiuliaAudio::adspDelayUs(void *cookie, unsigned us)
{
    (void)cookie;
    if (us >= 1000u) {
        IOSleep(us / 1000u);
    } else {
        IODelay(us);
    }
    return 0;
}

int GiuliaAudio::adspMetaAlloc(void *cookie, unsigned img_idx, const void *blob,
    size_t bytes, uint64_t *pa_out)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || img_idx >= GAB_IMAGES || !blob || !bytes || !pa_out || s->adspMetaMem[img_idx]) {
        return -1;
    }
    size_t allocBytes = (bytes + 0x3fffu) & ~(size_t)0x3fffu;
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
        pa >= GAAP_META_PA_LIMIT || allocBytes > GAAP_META_PA_LIMIT - pa) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    /* Explicit byte write avoids DC ZVA on WriteCombine normal-NC memory. */
    volatile uint8_t *dst = (volatile uint8_t *)cpu;
    const uint8_t *src = (const uint8_t *)blob;
    for (size_t i = 0u; i < bytes; i++) {
        dst[i] = src[i];
    }
    for (size_t i = bytes; i < allocBytes; i++) {
        dst[i] = 0u;
    }
#if defined(__aarch64__)
    if (!gaap_aarch64_cache_clean(cpu, allocBytes)) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
#endif
    s->adspMetaMem[img_idx] = mem;
    *pa_out = pa;
    return 0;
}

void GiuliaAudio::adspMetaFree(void *cookie, unsigned img_idx)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || img_idx >= GAB_IMAGES) {
        return;
    }
    OSSafeReleaseNULL(s->adspMetaMem[img_idx]);
}

int GiuliaAudio::adspCarveoutWrite(void *cookie, uint64_t pa, const void *src, size_t bytes)
{
    (void)cookie;
    if (!bytes || pa < GAAP_CARVEOUT_PHYS || pa - GAAP_CARVEOUT_PHYS > GAAP_CARVEOUT_BYTES ||
        bytes > GAAP_CARVEOUT_BYTES - (pa - GAAP_CARVEOUT_PHYS)) {
        return -1;
    }
    uint64_t mapPa = pa & ~UINT64_C(0xfff);
    size_t lead = (size_t)(pa - mapPa);
    size_t mapBytes = (lead + bytes + 0xfffu) & ~(size_t)0xfffu;
    if (mapPa < GAAP_CARVEOUT_PHYS || mapBytes > GAAP_CARVEOUT_BYTES - (mapPa - GAAP_CARVEOUT_PHYS)) {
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
        const uint8_t *in = (const uint8_t *)src;
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = in[i];
        }
    } else {
        for (size_t i = 0u; i < bytes; i++) {
            dst[i] = 0u;
        }
    }
    int ok = 1;
#if defined(__aarch64__)
    ok = gaap_aarch64_cache_clean(base, mapBytes);
#endif
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(desc);
    return ok ? 0 : -1;
}

volatile uint8_t *GiuliaAudio::adspSmemMapFn(void *cookie, uint64_t pa, size_t bytes)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || pa != GAAP_SMEM_PHYS || bytes != GAAP_SMEM_BYTES) {
        return NULL;
    }
    if (!s->adspSmemDesc) {
        s->adspSmemDesc = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)pa, (IOByteCount)bytes, kIODirectionInOut);
        s->adspSmemMap = s->adspSmemDesc ? s->adspSmemDesc->map(kIOMapWriteCombineCache) : NULL;
    }
    if (!s->adspSmemMap || s->adspSmemMap->getVirtualAddress() == 0 ||
        s->adspSmemMap->getLength() < (IOByteCount)bytes) {
        OSSafeReleaseNULL(s->adspSmemMap);
        OSSafeReleaseNULL(s->adspSmemDesc);
        return NULL;
    }
    return (volatile uint8_t *)(uintptr_t)s->adspSmemMap->getVirtualAddress();
}

void GiuliaAudio::adspSmemUnmapFn(void *cookie, volatile uint8_t *va, size_t bytes)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    (void)va;(void)bytes;
    if (!s) {
        return;
    }
    OSSafeReleaseNULL(s->adspSmemMap);
    OSSafeReleaseNULL(s->adspSmemDesc);
}

int GiuliaAudio::adspMmioRead32(void *cookie, uint64_t pa, uint32_t *val)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !val || !s->ensureAdspMmioMapped()) {
        return -1;
    }
    if (pa == GAAP_MUTEX_PHYS) {
        uintptr_t base = (uintptr_t)s->adspHwlMap->getVirtualAddress();
#if defined(__aarch64__)
        *val = gaap_aarch64_mmio_read32(base, 0u);
#else
        *val = *(const volatile uint32_t *)base;
#endif
        return 0;
    }
    if (pa >= GAAP_IPCC_MPROC_PHYS && pa <= GAAP_IPCC_MPROC_PHYS + 8ULL && ((pa & 3ULL) == 0ULL)) {
        uintptr_t base = (uintptr_t)s->adspIpccMap->getVirtualAddress();
        uint32_t off = (uint32_t)(pa - GAAP_IPCC_MPROC_PHYS);
#if defined(__aarch64__)
        *val = gaap_aarch64_mmio_read32(base, off);
#else
        *val = *(const volatile uint32_t *)(base + (uintptr_t)off);
#endif
        return 0;
    }
    return -1;
}

int GiuliaAudio::adspMmioWrite32(void *cookie, uint64_t pa, uint32_t val)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !s->ensureAdspMmioMapped()) {
        return -1;
    }
    if (pa == GAAP_MUTEX_PHYS && (val == 0u || val == 1u)) {
        uintptr_t base = (uintptr_t)s->adspHwlMap->getVirtualAddress();
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, 0u, val);
#else
        *(volatile uint32_t *)base = val;
#endif
        return 0;
    }
    if (pa == GAAP_IPCC_SEND_PHYS &&
        (val == GAAP_IPCC_ADSP_GLINK || val == GAAP_IPCC_ADSP_SMP2P)) {
#if GIULIA_PLATFORM_BROKER_ENABLED
        if (!s->adspIpccBrokerClaimed) {
            if (gpr_global_initialize() != GPR_OK || !gpr_global_legacy_ipcc_claim(2u, s)) {
                return -1;
            }
            s->adspIpccBrokerClaimed = true;
        }
        if (!gpr_global_legacy_ipcc_owns(2u, s)) {
            return -1;
        }
#endif
        uintptr_t base = (uintptr_t)s->adspIpccMap->getVirtualAddress();
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, 0x0cu, val);
#else
        *(volatile uint32_t *)(base + 0x0cu) = val;
#endif
        return 0;
    }
    return -1;
}

void GiuliaAudio::adspBarrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

int GiuliaAudio::adspAopLoadState(void *cookie, unsigned enable)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s) {
        return -1;
    }
#if GIULIA_PLATFORM_BROKER_ENABLED
    if (!giulia_platform_qmp_available()) {
        return -10;
    }
#endif
    uint32_t words[GAAP_QMP_CMD_WORDS];
    if (gaap_format_qmp_load_state(enable ? 1u : 0u, words) != GAAP_OK) {
        return -1;
    }
    IOMemoryDescriptor *ramDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)QPT_MSGRAM_PA, (IOByteCount)QPT_MSGRAM_BYTES, kIODirectionInOut);
    IOMemoryMap *ramMap = ramDesc ? ramDesc->map(kIOMapInhibitCache) : NULL;
    IOMemoryDescriptor *ipccDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GAAP_IPCC_MPROC_PHYS, (IOByteCount)GSPP_IPCC_MPROC_BYTES, kIODirectionInOut);
    IOMemoryMap *ipccMap = ipccDesc ? ipccDesc->map(kIOMapInhibitCache) : NULL;
    int rc = -2;
    if (ramMap && ramMap->getVirtualAddress() != 0 &&
        ipccMap && ipccMap->getVirtualAddress() != 0 &&
        !s->adspQmpCtx.qmp_claimed && !s->adspQmpCtx.ipcc_claimed) {
        gaap_zero(&s->adspQmpCtx, sizeof(s->adspQmpCtx));
        s->adspQmpCtx.ram = (uintptr_t)ramMap->getVirtualAddress();
        s->adspQmpCtx.ipcc = (uintptr_t)ipccMap->getVirtualAddress();
        s->adspQmpCtx.epoch = ++s->qmpEpoch;
        struct qpt_io qio = {
            &s->adspQmpCtx, QPT_MSGRAM_BYTES,
            gaap_qmp_read32, gaap_qmp_write32, gaap_qmp_barrier,
            gaap_qmp_kick, gaap_qmp_now_us, gaap_qmp_delay_us,
            gaap_qmp_claim, gaap_qmp_owns, gaap_qmp_release
        };
        struct qpt_state qst;
        gaap_zero(&qst, sizeof(qst));
        rc = qpt_open(&qio, &qst);
        if (rc == QPT_OK) {
            rc = qpt_send(&qio, &qst, words, GAAP_QMP_CMD_BYTES);
            int closeRc = qpt_close(&qio, &qst);
            if (rc == QPT_OK && closeRc != QPT_OK) {
                rc = closeRc;
            }
        }
        s->adspQmpCtx.ram = 0u;
        s->adspQmpCtx.ipcc = 0u;
    }
    OSSafeReleaseNULL(ipccMap);
    OSSafeReleaseNULL(ipccDesc);
    OSSafeReleaseNULL(ramMap);
    OSSafeReleaseNULL(ramDesc);
    return rc;
}

void GiuliaAudio::adspCheckpoint(void *cookie, const char *step, uint32_t a, uint32_t b)
{
    (void)cookie;
    IOLog("GIULIA AUDIO ADSP: step=%s a=%#x b=%#x\n", step ? step : "?", (unsigned)a, (unsigned)b);
    IOSleep(15);
}

struct gaap_ops GiuliaAudio::adspOps()
{
    struct gaap_ops o = {
        this,
        GiuliaAudio::adspVerifyPack,
        GiuliaAudio::adspSmcCall,
        GiuliaAudio::adspDelayMs,
        GiuliaAudio::adspDelayUs,
        GiuliaAudio::adspMetaAlloc,
        GiuliaAudio::adspMetaFree,
        GiuliaAudio::adspCarveoutWrite,
        GiuliaAudio::adspSmemMapFn,
        GiuliaAudio::adspSmemUnmapFn,
        GiuliaAudio::adspMmioRead32,
        GiuliaAudio::adspMmioWrite32,
        GiuliaAudio::adspBarrier,
        GiuliaAudio::adspAopLoadState,
        GiuliaAudio::adspCheckpoint
    };
    return o;
}

int GiuliaAudio::adspToneDmaAlloc(void *cookie, size_t bytes, uint8_t **cpu_va_out, uint64_t *pa_out)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !bytes || (bytes & 0xfffu) != 0u || bytes > 0x40000u ||
        !cpu_va_out || !pa_out || s->adspToneDmaMem) {
        return -1;
    }
    IOBufferMemoryDescriptor *mem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        bytes, 0x4000u);
    if (!mem) {
        return -1;
    }
    IOByteCount span = 0u;
    uint64_t pa = (uint64_t)mem->getPhysicalSegment(0u, &span, kIOMemoryMapperNone);
    uint8_t *cpu = (uint8_t *)mem->getBytesNoCopy();
    if (!cpu || span < (IOByteCount)bytes || (pa & 0xfffULL) != 0ULL ||
        pa >= GAAP_META_PA_LIMIT || bytes > GAAP_META_PA_LIMIT - pa) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    s->adspToneDmaMem = mem;
    *cpu_va_out = cpu;
    *pa_out = pa;
    return 0;
}

void GiuliaAudio::adspToneDmaFree(void *cookie)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s) {
        return;
    }
    OSSafeReleaseNULL(s->adspToneDmaMem);
}

int GiuliaAudio::adspToneDmaClean(void *cookie, const void *cpu_va, size_t bytes)
{
    (void)cookie;
#if defined(__aarch64__)
    return gaap_aarch64_cache_clean(cpu_va, bytes) ? 0 : -1;
#else
    (void)cpu_va;(void)bytes;
    return 0;
#endif
}

int GiuliaAudio::adspToneSmmuMap(void *cookie, uint64_t dma_pa, size_t bytes,
    uint64_t *dsp_addr_out, uint32_t *cb_out, uint32_t *slots_out)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !dsp_addr_out || !cb_out || !slots_out || bytes != GAAP_TONE_DMA_BYTES) {
        return -1;
    }
    struct gaap_kernel_smmu_ctx *c = &s->adspSmmuCtx;
    if (c->mapped || c->state.changed || c->state.quarantined || c->tableMem || c->smmuDesc) {
        return -1;
    }
#if GIULIA_PLATFORM_BROKER_ENABLED
    if (gpr_global_initialize() != GPR_OK) {
        return -1;
    }
    c->epoch = ++s->smmuEpoch;
    if (gpr_global_open_epoch(c, c->epoch) != GPR_OK) {
        c->epoch = 0ULL;
        return -1;
    }
    const struct gpr_key k0 = {
        GPR_DMA_STREAM, 0u, GASM_AUDIO_SID0, GASM_AUDIO_MASK0, GASM_SMMU_PHYS, 0ULL
    };
    const struct gpr_key k1 = {
        GPR_DMA_STREAM, 0u, GASM_AUDIO_SID1, GASM_AUDIO_MASK1, GASM_SMMU_PHYS, 0ULL
    };
    if (gpr_global_claim(&k0, c, c->epoch, 0u, 0ULL, &c->streamTok[0]) != GPR_OK) {
        gaap_smmu_release_broker(c);
        return -1;
    }
    c->streamClaimed[0] = 1u;
    if (gpr_global_claim(&k1, c, c->epoch, 0u, 0ULL, &c->streamTok[1]) != GPR_OK) {
        gaap_smmu_release_broker(c);
        return -1;
    }
    c->streamClaimed[1] = 1u;
#endif
    IOBufferMemoryDescriptor *tmem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        GASM_TABLE_BYTES, 0x4000u);
    if (!tmem) {
        gaap_smmu_release_broker(c);
        return -1;
    }
    IOByteCount tspan = 0u;
    uint64_t tablePa = (uint64_t)tmem->getPhysicalSegment(0u, &tspan, kIOMemoryMapperNone);
    void *tableCpu = tmem->getBytesNoCopy();
    if (!tableCpu || tspan < (IOByteCount)GASM_TABLE_BYTES ||
        (tablePa & 0x3fffULL) != 0ULL || tablePa >= GASM_PA_LIMIT ||
        (uint64_t)GASM_TABLE_BYTES > GASM_PA_LIMIT - tablePa ||
        gaap_span_hits_adsp_or_smem(tablePa, (uint64_t)GASM_TABLE_BYTES) ||
        gasm_span_overlaps(tablePa, (uint64_t)GASM_TABLE_BYTES, dma_pa, (uint64_t)bytes)) {
        OSSafeReleaseNULL(tmem);
        gaap_smmu_release_broker(c);
        return -1;
    }
    gaap_wc_zero((uint8_t *)tableCpu, GASM_TABLE_BYTES);
    c->tableMem = tmem;

    c->smmuDesc = IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GASM_SMMU_PHYS, (IOByteCount)GASM_SMMU_BYTES, kIODirectionInOut);
    c->smmuMap = c->smmuDesc ? c->smmuDesc->map(kIOMapInhibitCache) : NULL;
    if (!c->smmuMap || c->smmuMap->getVirtualAddress() == 0 ||
        c->smmuMap->getLength() < (IOByteCount)GASM_SMMU_BYTES) {
        gaap_smmu_release_resources(c);
        return -1;
    }

    const struct gasm_io sio = {
        c, gaap_smmu_read32, gaap_smmu_write32, gaap_smmu_delay_us, gaap_smmu_clean
    };
    uint64_t dspAddr = 0ULL;
    int rc = gasm_take(&sio, &c->state, (uint64_t *)tableCpu, tablePa, dma_pa,
                       GASM_IOVA_BASE, bytes, &dspAddr);
    if (rc != GASM_OK) {
        IOLog("GIULIA AUDIO ADSP: smmu_map failed rc=%d off=%#x act=%#x exp=%#x quar=%u\n",
              rc, (unsigned)c->state.check_offset, (unsigned)c->state.check_actual,
              (unsigned)c->state.check_expected, (unsigned)c->state.quarantined);
        if (!c->state.changed && !c->state.quarantined) {
            gaap_smmu_release_resources(c);
        }
        return -1;
    }
    c->mapped = true;
    *dsp_addr_out = dspAddr;
    *cb_out = c->state.cb;
    *slots_out = ((c->state.slots[0] & 0xffffu) << 16) | (c->state.slots[1] & 0xffffu);
    return 0;
}

int GiuliaAudio::adspToneSmmuUnmap(void *cookie, uint32_t *fsr_out, uint64_t *far_out)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (fsr_out) *fsr_out = 0u;
    if (far_out) *far_out = 0ULL;
    if (!s) {
        return -1;
    }
    struct gaap_kernel_smmu_ctx *c = &s->adspSmmuCtx;
    if (!c->mapped && !c->state.changed) {
        return 0;
    }
    const struct gasm_io sio = {
        c, gaap_smmu_read32, gaap_smmu_write32, gaap_smmu_delay_us, gaap_smmu_clean
    };
    uint32_t fsr = 0u;
    uint64_t far = 0ULL;
    uint32_t fsynr0 = 0u;
    uint32_t fsynr1 = 0u;
    gasm_read_fault(&sio, &c->state, &fsr, &far, &fsynr0, &fsynr1);
    if (fsr_out) *fsr_out = fsr;
    if (far_out) *far_out = far;
    if ((fsr & GASM_FSR_FAULT_MASK) != 0u) {
        IOLog("GIULIA AUDIO ADSP: smmu_fault cb=%u fsr=%#x far=%#llx fsynr0=%#x fsynr1=%#x\n",
              (unsigned)c->state.cb, (unsigned)fsr, (unsigned long long)far,
              (unsigned)fsynr0, (unsigned)fsynr1);
    }
    int rc = gasm_restore(&sio, &c->state);
    if (rc != GASM_OK) {
        IOLog("GIULIA AUDIO ADSP: smmu_restore failed rc=%d cb=%u quar=%u\n",
              rc, (unsigned)c->state.cb, (unsigned)c->state.quarantined);
        return -1;
    }
    gaap_smmu_release_resources(c);
    return 0;
}

int GiuliaAudio::adspToneAmpOpen(void *cookie)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !gaap_kernel_amp_map(&s->adspAmpCtx)) {
        IOLog("GIULIA AUDIO ADSP: amp_open map failed\n");
        return -1;
    }
    const struct gsia9177_live_io live_io = {
        &s->adspAmpCtx, gaap_kernel_amp_read32, gaap_kernel_amp_write32, gaap_kernel_amp_delay_us
    };
    int rc = gsia9177_i2c4_session_open(&live_io, 0u, &s->adspAmpCtx.session);
    if (rc != GSIA9177_OK) {
        IOLog("GIULIA AUDIO ADSP: amp_open i2c4 session failed rc=%d irq=%#x\n",
              rc, (unsigned)s->adspAmpCtx.session.last_m_irq);
        gaap_kernel_amp_unmap(&s->adspAmpCtx);
        return -1;
    }
    return 0;
}

int GiuliaAudio::adspToneAmpClose(void *cookie)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s) {
        return -1;
    }
    int rc = 0;
    if (s->adspAmpCtx.mapped) {
        const struct gsia9177_live_io live_io = {
            &s->adspAmpCtx, gaap_kernel_amp_read32, gaap_kernel_amp_write32, gaap_kernel_amp_delay_us
        };
        if (gsia9177_i2c4_session_close(&live_io, &s->adspAmpCtx.session) != GSIA9177_OK) {
            rc = -1;
        }
        gaap_kernel_amp_unmap(&s->adspAmpCtx);
    }
    return rc;
}

int GiuliaAudio::adspToneI2sPinsSet(void *cookie, unsigned active)
{
    /* Ace 5 (giulia / SM8650) Secondary MI2S TLMM GPIOs (pinctrl-sm8650.c &
     * giulia-23851-audio-pineapple-overlay.dtsi):
     *   121=i2s1_sck, 122=i2s1_data0, 123=i2s1_ws (func=1, 4mA, no-pull)
     *   124=i2s1_data1 (func=1, 4mA, pull-down)
     */
    static const unsigned i2s_gpios[4] = { 121u, 122u, 123u, 124u };
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s) {
        return -1;
    }
    if (!active) {
        for (unsigned i = 0u; i < 4u; i++) {
            if (s->adspI2sPinsActive && s->adspI2sPinMap[i] &&
                s->adspI2sPinMap[i]->getVirtualAddress() != 0) {
                uintptr_t base = (uintptr_t)s->adspI2sPinMap[i]->getVirtualAddress();
#if defined(__aarch64__)
                gaap_aarch64_mmio_write32(base, GSIA9177_TLMM_CFG_OFF, s->adspI2sOrigCfg[i]);
#else
                *(volatile uint32_t *)(base + GSIA9177_TLMM_CFG_OFF) = s->adspI2sOrigCfg[i];
#endif
            }
            OSSafeReleaseNULL(s->adspI2sPinMap[i]);
            OSSafeReleaseNULL(s->adspI2sPinDesc[i]);
            s->adspI2sOrigCfg[i] = 0u;
        }
        s->adspI2sPinsActive = false;
        return 0;
    }
    if (s->adspI2sPinsActive) {
        return 0;
    }
    for (unsigned i = 0u; i < 4u; i++) {
        if (!gaap_gpio_allowed(i2s_gpios[i])) {
            (void)adspToneI2sPinsSet(s, 0u);
            return -1;
        }
        uint64_t pa = GSIA9177_TLMM_PHYS + (uint64_t)i2s_gpios[i] * (uint64_t)GSIA9177_TLMM_STRIDE;
        s->adspI2sPinDesc[i] = IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)pa, (IOByteCount)GSIA9177_TLMM_STRIDE, kIODirectionInOut);
        s->adspI2sPinMap[i] = s->adspI2sPinDesc[i] ?
            s->adspI2sPinDesc[i]->map(kIOMapInhibitCache) : NULL;
        if (!s->adspI2sPinMap[i] || s->adspI2sPinMap[i]->getVirtualAddress() == 0) {
            (void)adspToneI2sPinsSet(s, 0u);
            return -1;
        }
        uintptr_t base = (uintptr_t)s->adspI2sPinMap[i]->getVirtualAddress();
        uint32_t orig = 0xffffffffu;
#if defined(__aarch64__)
        orig = gaap_aarch64_mmio_read32(base, GSIA9177_TLMM_CFG_OFF);
#else
        orig = *(const volatile uint32_t *)(base + GSIA9177_TLMM_CFG_OFF);
#endif
        if (orig == 0xffffffffu || gsia9177_pin_is_egpio_remote(orig)) {
            (void)adspToneI2sPinsSet(s, 0u);
            return -1;
        }
        s->adspI2sOrigCfg[i] = orig;
    }
    s->adspI2sPinsActive = true;
    for (unsigned i = 0u; i < 4u; i++) {
        uintptr_t base = (uintptr_t)s->adspI2sPinMap[i]->getVirtualAddress();
        uint32_t pull = (i == 3u) ? 0x1u : 0x0u; /* pull-down on i2s1_data1 only */
        uint32_t next = (s->adspI2sOrigCfg[i] & ~GSIA9177_TLMM_RST_CFG_MASK) |
                        pull |
                        (1u << GSIA9177_TLMM_FUNC_SHIFT) |
                        (1u << GSIA9177_TLMM_DRV_SHIFT); /* func=1, 4mA */
#if defined(__aarch64__)
        gaap_aarch64_mmio_write32(base, GSIA9177_TLMM_CFG_OFF, next);
#else
        *(volatile uint32_t *)(base + GSIA9177_TLMM_CFG_OFF) = next;
#endif
    }
    return 0;
}

int GiuliaAudio::adspToneAmpRead16(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *val_out)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !s->adspAmpCtx.mapped || !s->adspAmpCtx.session.opened ||
        (addr7 != GSIA9177_ADDR_LEFT && addr7 != GSIA9177_ADDR_RIGHT) || !val_out) {
        return -1;
    }
    const struct gsia9177_live_io live_io = {
        &s->adspAmpCtx, gaap_kernel_amp_read32, gaap_kernel_amp_write32, gaap_kernel_amp_delay_us
    };
    return gsia9177_geni_i2c_read_reg16(&live_io, addr7, reg, val_out,
        GSIA9177_LIVE_DEFAULT_TIMEOUT_US, &s->adspAmpCtx.session.last_m_irq,
        &s->adspAmpCtx.session.writes_se7, &s->adspAmpCtx.session.aborts_issued) == GSIA9177_OK ? 0 : -1;
}

int GiuliaAudio::adspToneAmpWrite16(void *cookie, uint8_t addr7, uint8_t reg, uint16_t val)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !s->adspAmpCtx.mapped || !s->adspAmpCtx.session.opened ||
        (addr7 != GSIA9177_ADDR_LEFT && addr7 != GSIA9177_ADDR_RIGHT)) {
        return -1;
    }
    const struct gsia9177_live_io live_io = {
        &s->adspAmpCtx, gaap_kernel_amp_read32, gaap_kernel_amp_write32, gaap_kernel_amp_delay_us
    };
    return gsia9177_geni_i2c_write_reg16(&live_io, addr7, reg, val,
        GSIA9177_LIVE_DEFAULT_TIMEOUT_US, &s->adspAmpCtx.session.last_m_irq,
        &s->adspAmpCtx.session.writes_se7, &s->adspAmpCtx.session.aborts_issued) == GSIA9177_OK ? 0 : -1;
}

int GiuliaAudio::adspToneAmpSetReset(void *cookie, unsigned channel, unsigned asserted)
{
    GiuliaAudio *s = (GiuliaAudio *)cookie;
    if (!s || !s->adspAmpCtx.mapped) {
        return -1;
    }
    const struct gsia9177_live_io live_io = {
        &s->adspAmpCtx, gaap_kernel_amp_read32, gaap_kernel_amp_write32, gaap_kernel_amp_delay_us
    };
    return gsia9177_i2c4_session_set_reset(&live_io, &s->adspAmpCtx.session, channel, asserted) == GSIA9177_OK ? 0 : -1;
}

int GiuliaAudio::adspToneAmpDelayUs(void *cookie, uint32_t us)
{
    (void)cookie;
    return gaap_kernel_amp_delay_us(NULL, us) == GSIA9177_OK ? 0 : -1;
}

struct gaap_tone_ops GiuliaAudio::adspToneOps()
{
    struct gaap_tone_ops t;
    gaap_zero(&t, sizeof(t));
    t.cookie = this;
    t.dma_alloc = GiuliaAudio::adspToneDmaAlloc;
    t.dma_free = GiuliaAudio::adspToneDmaFree;
    t.dma_clean = GiuliaAudio::adspToneDmaClean;
    t.smmu_map = GiuliaAudio::adspToneSmmuMap;
    t.smmu_unmap = GiuliaAudio::adspToneSmmuUnmap;
    t.amp_open = GiuliaAudio::adspToneAmpOpen;
    t.amp_close = GiuliaAudio::adspToneAmpClose;
    t.i2s_pins_set = GiuliaAudio::adspToneI2sPinsSet;
    t.amp_io.cookie = this;
    t.amp_io.read_reg16 = GiuliaAudio::adspToneAmpRead16;
    t.amp_io.write_reg16 = GiuliaAudio::adspToneAmpWrite16;
    t.amp_io.set_reset = GiuliaAudio::adspToneAmpSetReset;
    t.amp_io.delay_us = GiuliaAudio::adspToneAmpDelayUs;
    t.amp_prog = NULL;
    t.duration_frames = GAAP_TONE_TOTAL_FRAMES;
    t.freq_hz = GSPF_TONE_DEFAULT_FREQ_HZ;
    t.peak_amp = GSPF_TONE_SAFE_MAX_PEAK;
    t.amp_gain_pct = GAAP_TONE_AMP_GAIN_PCT;
    t.channel_mask = GSPF_CH_MASK_STEREO;
    return t;
}
#endif /* KERNEL */

void GiuliaAudio::reportAdspStatus()
{
    int debug=0,adspOpt=0,mode=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    PE_parse_boot_argn("giulia_audio",&mode,sizeof(mode));
    struct gaap_ro_snapshot ro;
    struct gaap_memmap mm;
    gaap_zero(&ro,sizeof(ro));
    gaap_zero(&mm,sizeof(mm));
#if defined(KERNEL)
    fillAdspMemmap(&mm);
    IOMemoryDescriptor *smemDesc=NULL,*ipccDesc=NULL,*hwlDesc=NULL;
    IOMemoryMap *smemMap=NULL,*ipccMap=NULL,*hwlMap=NULL;
    struct gaap_kernel_ro_smem_ctx sctx={0u,0u};
    struct gaap_kernel_ro_ipcc_ctx ictx={0u,0u};
    struct gspp_smem_ro_io sio={&sctx,gaap_kernel_ro_smem_read,gaap_kernel_ro_barrier};
    struct gspp_ipcc_ro_io iio={&ictx,gaap_kernel_ro_ipcc_read32,NULL};
    if(gspp_validate_smem_span(GAAP_SMEM_PHYS,GAAP_SMEM_BYTES)==GSPP_OK) {
        smemDesc=IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GAAP_SMEM_PHYS,(IOByteCount)GAAP_SMEM_BYTES,kIODirectionIn);
        smemMap=smemDesc?smemDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;
        if(smemMap && smemMap->getVirtualAddress()!=0 && smemMap->getLength()>=(IOByteCount)GAAP_SMEM_BYTES) {
            sctx.base=(uintptr_t)smemMap->getVirtualAddress();
            sctx.bytes=GAAP_SMEM_BYTES;
        }
    }
    ipccDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GAAP_IPCC_MPROC_PHYS,(IOByteCount)GSPP_IPCC_MPROC_BYTES,kIODirectionIn);
    ipccMap=ipccDesc?ipccDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;
    hwlDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GAAP_MUTEX_PHYS,(IOByteCount)0x1000u,kIODirectionIn);
    hwlMap=hwlDesc?hwlDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;
    if(ipccMap && ipccMap->getVirtualAddress()!=0 && ipccMap->getLength()>=(IOByteCount)GSPP_IPCC_MPROC_BYTES) {
        ictx.ipcc_base=(uintptr_t)ipccMap->getVirtualAddress();
    }
    if(hwlMap && hwlMap->getVirtualAddress()!=0 && hwlMap->getLength()>=4u) {
        ictx.hwl_base=(uintptr_t)hwlMap->getVirtualAddress();
        iio.read_hwlock32=gaap_kernel_ro_hwl_read32;
    }
    (void)gaap_status_ro(&mm,pack,packBytes,(uint32_t)firmwareVerified,
        (uint32_t)(debug==1),(uint32_t)(adspOpt==1),(uint32_t)(mode==1),
        sctx.base?&sio:NULL,ictx.ipcc_base?&iio:NULL,&ro);
    OSSafeReleaseNULL(hwlMap);OSSafeReleaseNULL(hwlDesc);
    OSSafeReleaseNULL(ipccMap);OSSafeReleaseNULL(ipccDesc);
    OSSafeReleaseNULL(smemMap);OSSafeReleaseNULL(smemDesc);
#else
    mm.xnu_ram_base=(uint64_t)gPhysBase;
    mm.xnu_ram_bytes=(uint64_t)gPhysSize;
    (void)gaap_status_ro(&mm,pack,packBytes,(uint32_t)firmwareVerified,
        (uint32_t)(debug==1),(uint32_t)(adspOpt==1),(uint32_t)(mode==1),
        NULL,NULL,&ro);
#endif
    char line[384];
    if(giulia_audio_adsp_format_status(adspPas,&ro,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    if(giulia_audio_adsp_format_detail(adspPas,&ro,line,sizeof(line))>0u)
        IOLog("%s\n",line);
}

void GiuliaAudio::runAdspStart()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1 || !firmwareVerified || !pack) {
        IOLog("GIULIA AUDIO ADSP: start rejected debug=%d opt_in=%d fw_ok=%u writes=0\n",
            debug,adspOpt,(unsigned)firmwareVerified);
        reportAdspStatus();
        return;
    }
#if defined(KERNEL)
    if(!pinned){retain();pinned=true;}
    struct gaap_config cfg;
    gaap_default_config(&cfg);
    cfg.debug_enabled=1u;
    cfg.adsp_opt_in=1u;
    struct gaap_memmap mm;
    fillAdspMemmap(&mm);
    struct gaap_ops ops=adspOps();
    int rc=gaap_start(&ops, &cfg, &mm, pack, packBytes, adspPas);
    IOLog("GIULIA AUDIO ADSP: start completed rc=%d stage=%s pas36=%u pas1=%u smp2p=%u glink=%u spf=%u rb=%u quar=%u\n",
        rc,gaap_stage_name(adspPas->stage),(unsigned)adspPas->pas36_auth,(unsigned)adspPas->pas1_auth,
        (unsigned)adspPas->smp2p_ready,(unsigned)adspPas->glink_channel_ready,
        (unsigned)adspPas->spf_ready,(unsigned)adspPas->rollback_ok,(unsigned)adspPas->quarantined);
    if(rc==GAAP_OK && adspPas->transport.open_ch_count>0u) {
        IOLog("GIULIA AUDIO ADSP GLINK: open_n=%u chs=%s q_tot=%u rxd=%u\n",
            (unsigned)adspPas->transport.open_ch_count,
            adspPas->transport.ch_names[0]?adspPas->transport.ch_names:"-",
            (unsigned)adspPas->spf_queries_sent,
            (unsigned)adspPas->transport.rx_data_cmds);
    }
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP: start unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::runAdspStop()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1) {
        IOLog("GIULIA AUDIO ADSP: stop rejected debug=%d opt_in=%d writes=0\n",debug,adspOpt);
        return;
    }
#if defined(KERNEL)
    if(adspBridgeActive) {
        (void)bridgeStopLocked();
    }
    struct gaap_ops ops=adspOps();
    int rc=gaap_stop(&ops,adspPas);
    if(rc==GAAP_OK) {
        releaseAdspMmio();
    }
    IOLog("GIULIA AUDIO ADSP: stop completed rc=%d stage=%s quar=%u\n",
        rc,gaap_stage_name(adspPas->stage),(unsigned)adspPas->quarantined);
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP: stop unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::runAdspSpf()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1) {
        IOLog("GIULIA AUDIO ADSP: spf rejected debug=%d opt_in=%d writes=0\n",debug,adspOpt);
        return;
    }
#if defined(KERNEL)
    struct gaap_ops ops=adspOps();
    struct gaap_spf_report rep;
    char line[384];
    (void)gaap_spf_handshake(&ops,adspPas,GAAP_DEFAULT_GLINK_MS,&rep);
    if(giulia_audio_adsp_format_spf(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    if(giulia_audio_adsp_format_spf_diag(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP: spf unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::runAdspTone()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1 || !firmwareVerified || !pack) {
        IOLog("GIULIA AUDIO ADSP: tone rejected debug=%d opt_in=%d fw_ok=%u writes=0\n",
            debug,adspOpt,(unsigned)firmwareVerified);
        return;
    }
#if defined(KERNEL)
    if(!pinned){retain();pinned=true;}
    struct gaap_ops ops=adspOps();
    struct gaap_tone_ops tops=adspToneOps();
    struct gaap_tone_report rep;
    char line[384];
    (void)gaap_play_tone(&ops,&tops,adspPas,&rep);
    if(giulia_audio_adsp_format_tone(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    if(giulia_audio_adsp_format_tone_diag(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP: tone unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::runAdspChime()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1 || !firmwareVerified || !pack) {
        IOLog("GIULIA AUDIO ADSP: chime rejected debug=%d opt_in=%d fw_ok=%u writes=0\n",
            debug,adspOpt,(unsigned)firmwareVerified);
        return;
    }
#if defined(KERNEL)
    if(adspBridgeActive) {
        IOLog("GIULIA AUDIO ADSP CHIME: rejected=bridge-active\n");
        return;
    }
    if(!adspStream) {
        adspStream=(struct gaap_stream_session *)IOMalloc(sizeof(*adspStream));
        if(!adspStream) {
            IOLog("GIULIA AUDIO ADSP CHIME: rejected=no-memory\n");
            return;
        }
        bzero(adspStream,sizeof(*adspStream));
    }
    if(!pinned){retain();pinned=true;}
    struct gaap_ops ops=adspOps();
    struct gaap_tone_ops tops=adspToneOps();
    tops.amp_gain_pct=GAST_CHIME_GAIN_PCT;
    tops.peak_amp=(uint16_t)GAST_MAX_PEAK_ABS;
    struct gaap_tone_report rep;
    char line[384];
    (void)gaap_play_chime(&ops,&tops,adspPas,adspStream,&rep);
    if(giulia_audio_adsp_format_chime(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    if(giulia_audio_adsp_format_tone_diag(&rep,line,sizeof(line))>0u)
        IOLog("%s\n",line);
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP: chime unavailable in host shim writes=0\n");
#endif
}

#if defined(KERNEL)
struct gaap_uc_call_ctx {
    GiuliaAudio *self;
    void *owner;
};

bool GiuliaAudio::ensureBridgeRingAllocatedLocked()
{
    if(adspBridgeRingMem) {
        return true;
    }
    IOBufferMemoryDescriptor *mem=IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMapCopybackCache,
        GAST_RING_SHM_BYTES, 0x4000u);
    if(!mem) {
        return false;
    }
    void *va=mem->getBytesNoCopy();
    if(!va || gast_ring_init(va,GAST_RING_SHM_BYTES)!=GAST_OK) {
        OSSafeReleaseNULL(mem);
        return false;
    }
    adspBridgeRingMem=mem;
    return true;
}

uint32_t GiuliaAudio::bridgeFlagsLocked() const
{
    uint32_t fl=0u;
    if(adspPas && adspPas->running && !adspPas->quarantined) {
        fl|=GAST_FLAG_ADSP_RUNNING;
    }
    if(adspPas && adspPas->spf_ready && !adspPas->quarantined) {
        fl|=GAST_FLAG_SPF_READY;
    }
    if(adspBridgeActive && adspStream && adspStream->open) {
        fl|=GAST_FLAG_STREAM_OPEN;
        if(adspStream->amp_unmuted) {
            fl|=GAST_FLAG_AMP_UNMUTED;
        }
        if(adspStream->faulted) {
            fl|=GAST_FLAG_FAULTED;
        }
    }
    if((adspPas && adspPas->tone_dma_pinned) || (adspStream && adspStream->dma_pinned)) {
        fl|=GAST_FLAG_DMA_PINNED;
    }
    return fl;
}

void GiuliaAudio::syncBridgeRingHeaderLocked()
{
    if(!adspBridgeRingMem) {
        return;
    }
    struct gast_ring_hdr *h=(struct gast_ring_hdr *)adspBridgeRingMem->getBytesNoCopy();
    if(!h || !gast_ring_hdr_valid(h,GAST_RING_SHM_BYTES)) {
        return;
    }
    uint32_t fl=bridgeFlagsLocked();
    __atomic_store_n(&h->active_flags,fl,__ATOMIC_RELEASE);
    if(adspStream) {
        __atomic_store_n(&h->frames_played,adspStream->frames_played,__ATOMIC_RELEASE);
        __atomic_store_n(&h->underruns,adspStream->underruns,__ATOMIC_RELEASE);
        __atomic_store_n(&h->silence_ms,adspStream->silence_ms,__ATOMIC_RELEASE);
        __atomic_store_n(&h->gain_pct,adspStream->gain_pct,__ATOMIC_RELEASE);
        __atomic_store_n(&h->channel_mask,adspStream->channel_mask,__ATOMIC_RELEASE);
        __atomic_store_n(&h->smmu_cb,adspStream->smmu_cb,__ATOMIC_RELEASE);
        __atomic_store_n(&h->smmu_fsr,adspStream->smmu_fsr,__ATOMIC_RELEASE);
        __atomic_store_n(&h->last_error,adspStream->last_error,__ATOMIC_RELEASE);
    }
}

int GiuliaAudio::bridgeStartLocked(void *owner,uint32_t gainPct,uint32_t channelMask)
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1 || !firmwareVerified || !pack ||
       !adspPas || !adspPas->running || adspPas->quarantined) {
        return GAST_E_NOT_READY;
    }
    if(adspPas->tone_dma_pinned) {
        return GAST_E_FAULT;
    }
    if(adspBridgeActive) {
        return (owner && adspBridgeOwner==owner) ? GAST_OK : GAST_E_BUSY;
    }
    if(gainPct>GAST_MAX_GAIN_PCT) {
        return GAST_E_GAIN_CAP;
    }
    if(channelMask==0u || (channelMask & ~GSPF_CH_MASK_STEREO)!=0u) {
        return GAST_E_INVAL;
    }
    if(!ensureBridgeRingAllocatedLocked()) {
        return GAST_E_IO;
    }
    if(!adspStream) {
        adspStream=(struct gaap_stream_session *)IOMalloc(sizeof(*adspStream));
        if(!adspStream) {
            return GAST_E_IO;
        }
        bzero(adspStream,sizeof(*adspStream));
    }
    if(!pinned){retain();pinned=true;}
    /* Reset ring cursors cleanly on stream start so stale audio never plays. */
    void *ringVa=adspBridgeRingMem->getBytesNoCopy();
    if(ringVa) {
        (void)gast_ring_init(ringVa,GAST_RING_SHM_BYTES);
    }
    struct gaap_ops ops=adspOps();
    struct gaap_tone_ops tops=adspToneOps();
    int rc=gaap_stream_open(&ops,&tops,adspPas,gainPct,channelMask,adspStream);
    if(rc!=GAAP_OK) {
        syncBridgeRingHeaderLocked();
        return GAST_E_FAULT;
    }
    adspBridgeActive=true;
    adspBridgeOwner=owner;
    adspBridgeSilentHalfTick=false;
    syncBridgeRingHeaderLocked();
    IOLog("GIULIA AUDIO ADSP BRIDGE: state=open gain=%u%% ch_mask=%u cb=%u ring_frames=%u automute_ms=%u\n",
        (unsigned)adspStream->gain_pct,(unsigned)adspStream->channel_mask,
        (unsigned)adspStream->smmu_cb,(unsigned)GAST_RING_FRAMES,
        (unsigned)GAST_SILENCE_AUTOMUTE_MS);
    return GAST_OK;
}

int GiuliaAudio::bridgeStopLocked()
{
    if(!adspBridgeActive || !adspStream) {
        adspBridgeActive=false;
        adspBridgeOwner=NULL;
        syncBridgeRingHeaderLocked();
        return GAST_OK;
    }
    struct gaap_ops ops=adspOps();
    struct gaap_tone_ops tops=adspToneOps();
    int rc=gaap_stream_close(&ops,&tops,adspPas,adspStream);
    adspBridgeActive=false;
    adspBridgeOwner=NULL;
    adspBridgeSilentHalfTick=false;
    syncBridgeRingHeaderLocked();
    IOLog("GIULIA AUDIO ADSP BRIDGE: state=closed rc=%d frames=%llu underruns=%llu mute=%u fsr=%#x pin=%u\n",
        rc,(unsigned long long)adspStream->frames_played,
        (unsigned long long)adspStream->underruns,
        (unsigned)adspStream->amp_muted_ok,
        (unsigned)adspStream->smmu_fsr,(unsigned)adspStream->dma_pinned);
    return (rc==GAAP_OK) ? GAST_OK : GAST_E_FAULT;
}

void GiuliaAudio::pumpAdspBridgeLocked()
{
    if(!adspBridgeActive || !adspStream || !adspStream->open || !adspBridgeRingMem) {
        return;
    }
    void *ringVa=adspBridgeRingMem->getBytesNoCopy();
    if(!ringVa) {
        return;
    }
    struct gaap_ops ops=adspOps();
    struct gaap_tone_ops tops=adspToneOps();
    uint32_t avail=gast_ring_available(ringVa,GAST_RING_SHM_BYTES);
    int pumped=0;

    while(gaap_stream_free_slots(adspStream)>0u &&
          (avail>=GAST_RING_PERIOD_FRAMES ||
           (avail>0u && adspStream->fsm.bufs_in_flight==0u))) {
        uint32_t got=0u;
        int rrc=gast_ring_read_period(ringVa,GAST_RING_SHM_BYTES,
                                      adspStream->stage_pcm,GAST_RING_PERIOD_FRAMES,&got);
        if(rrc!=GAST_OK || got==0u) {
            break;
        }
        int prc=gaap_stream_pump_period(&ops,&tops,adspPas,adspStream,
                                        adspStream->stage_pcm,got,1,1,0);
        if(prc!=GAAP_OK) {
            IOLog("GIULIA AUDIO ADSP BRIDGE: fault during pump rc=%d -> closing\n",prc);
            (void)bridgeStopLocked();
            return;
        }
        pumped=1;
        adspBridgeSilentHalfTick=false;
        avail=gast_ring_available(ringVa,GAST_RING_SHM_BYTES);
    }

    if(!pumped) {
        /* Worker wakes every 10 ms; emit one 20 ms silence/poll step every 2nd tick. */
        adspBridgeSilentHalfTick=!adspBridgeSilentHalfTick;
        if(!adspBridgeSilentHalfTick) {
            int prc=gaap_stream_pump_period(&ops,&tops,adspPas,adspStream,
                                            NULL,0u,0,1,0);
            if(prc!=GAAP_OK && prc!=GAAP_E_STATE) {
                IOLog("GIULIA AUDIO ADSP BRIDGE: fault during idle poll rc=%d -> closing\n",prc);
                (void)bridgeStopLocked();
                return;
            }
        }
    }
    syncBridgeRingHeaderLocked();
}

int GiuliaAudio::ucGetInfoCb(void *cookie,struct gast_uc_info_rsp *out)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    GiuliaAudio *s=ctx->self;
    out->abi_version=GAST_ABI_VERSION;
    out->sample_rate=GAST_RING_SAMPLE_RATE;
    out->channels=GAST_RING_CHANNELS;
    out->bits_per_sample=GAST_RING_BITS;
    out->period_frames=GAST_RING_PERIOD_FRAMES;
    out->ring_frames=GAST_RING_FRAMES;
    out->ring_shm_bytes=GAST_RING_SHM_BYTES;
    out->max_gain_pct=GAST_MAX_GAIN_PCT;
    out->active_flags=s->bridgeFlagsLocked();
    out->silence_automute_ms=GAST_SILENCE_AUTOMUTE_MS;
    if(s->adspStream) {
        out->gain_pct=s->adspStream->gain_pct;
        out->channel_mask=s->adspStream->channel_mask;
        out->smmu_cb=s->adspStream->smmu_cb;
        out->smmu_fsr=s->adspStream->smmu_fsr;
        out->frames_played=s->adspStream->frames_played;
        out->underruns=s->adspStream->underruns;
        out->last_error=s->adspStream->last_error;
    } else {
        out->gain_pct=GAST_CHIME_GAIN_PCT;
        out->channel_mask=GSPF_CH_MASK_STEREO;
    }
    return GAST_OK;
}

int GiuliaAudio::ucStreamStartCb(void *cookie,uint32_t gainPct,uint32_t channelMask)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    return ctx->self->bridgeStartLocked(ctx->owner,gainPct,channelMask);
}

int GiuliaAudio::ucStreamStopCb(void *cookie)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    GiuliaAudio *s=ctx->self;
    if(s->adspBridgeActive && s->adspBridgeOwner!=NULL && s->adspBridgeOwner!=ctx->owner) {
        return GAST_E_BUSY;
    }
    return s->bridgeStopLocked();
}

int GiuliaAudio::ucSetVolumeCb(void *cookie,uint32_t gainPct,uint32_t channelMask)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    GiuliaAudio *s=ctx->self;
    if(!s->adspBridgeActive || !s->adspStream || !s->adspStream->open) {
        return GAST_E_NOT_READY;
    }
    if(s->adspBridgeOwner!=NULL && s->adspBridgeOwner!=ctx->owner) {
        return GAST_E_BUSY;
    }
    struct gaap_ops ops=s->adspOps();
    struct gaap_tone_ops tops=s->adspToneOps();
    int rc=gaap_stream_set_volume(&ops,&tops,s->adspStream,gainPct,channelMask);
    s->syncBridgeRingHeaderLocked();
    return (rc==GAAP_OK) ? GAST_OK : GAST_E_INVAL;
}

int GiuliaAudio::ucPushPcmCb(void *cookie,const uint8_t *pcm,uint32_t frames,uint32_t format,
                             struct gast_uc_push_rsp *out)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    GiuliaAudio *s=ctx->self;
    if(!s->adspBridgeActive || !s->adspBridgeRingMem) {
        return GAST_E_NOT_READY;
    }
    if(s->adspBridgeOwner!=NULL && s->adspBridgeOwner!=ctx->owner) {
        return GAST_E_BUSY;
    }
    void *ringVa=s->adspBridgeRingMem->getBytesNoCopy();
    if(!ringVa) {
        return GAST_E_IO;
    }
    const uint8_t *src=pcm;
    uint8_t s16Tmp[960]; /* max 240 S32LE stereo frames (1920 B in) -> 960 B S16LE out */
    if(format==GAST_PUSH_FMT_S32LE) {
        if(frames>240u || gast_convert_s32le_to_s16le(pcm,s16Tmp,frames)!=GAST_OK) {
            return GAST_E_INVAL;
        }
        src=s16Tmp;
    }
    uint32_t written=0u;
    int rc=gast_ring_write(ringVa,GAST_RING_SHM_BYTES,src,frames,&written);
    uint32_t avail=gast_ring_available(ringVa,GAST_RING_SHM_BYTES);
    out->frames_written=written;
    out->frames_buffered=avail;
    out->ring_free_frames=(avail<=GAST_RING_FRAMES) ? (GAST_RING_FRAMES-avail) : 0u;
    return rc;
}

int GiuliaAudio::ucGetStatsCb(void *cookie,struct gast_uc_stats_rsp *out)
{
    struct gaap_uc_call_ctx *ctx=(struct gaap_uc_call_ctx *)cookie;
    GiuliaAudio *s=ctx->self;
    out->active_flags=s->bridgeFlagsLocked();
    if(s->adspBridgeRingMem) {
        const struct gast_ring_hdr *h=(const struct gast_ring_hdr *)s->adspBridgeRingMem->getBytesNoCopy();
        if(h && gast_ring_hdr_valid(h,GAST_RING_SHM_BYTES)) {
            out->overruns=__atomic_load_n(&h->overruns,__ATOMIC_ACQUIRE);
        }
    }
    if(s->adspStream) {
        out->frames_played=s->adspStream->frames_played;
        out->bufs_completed=(uint64_t)s->adspStream->fsm.bufs_completed;
        out->underruns=s->adspStream->underruns;
        out->silence_ms=s->adspStream->silence_ms;
        out->gain_pct=s->adspStream->gain_pct;
        out->channel_mask=s->adspStream->channel_mask;
        out->smmu_cb=s->adspStream->smmu_cb;
        out->smmu_fsr=s->adspStream->smmu_fsr;
        out->last_error=s->adspStream->last_error;
    }
    return GAST_OK;
}

IOReturn GiuliaAudio::ucCopyRingMemory(IOMemoryDescriptor **memoryOut)
{
    if(!memoryOut) {
        return kIOReturnBadArgument;
    }
    *memoryOut=NULL;
    if(!lock) {
        return kIOReturnNotReady;
    }
    IOLockLock(lock);
    bool ok=ensureBridgeRingAllocatedLocked();
    if(ok && adspBridgeRingMem) {
        syncBridgeRingHeaderLocked();
        adspBridgeRingMem->retain();
        *memoryOut=adspBridgeRingMem;
    }
    IOLockUnlock(lock);
    return ok ? kIOReturnSuccess : kIOReturnNoMemory;
}

int GiuliaAudio::ucDispatch(void *clientOwner,uint32_t selector,const void *inBuf,size_t inLen,
                            void *outBuf,size_t outCap,size_t *outLen)
{
    if(!lock) {
        if(outLen)*outLen=0u;
        return GAST_E_NOT_READY;
    }
    IOLockLock(lock);
    struct gaap_uc_call_ctx ctx={this,clientOwner};
    struct gast_uc_ops uops={
        &ctx,
        GiuliaAudio::ucGetInfoCb,
        GiuliaAudio::ucStreamStartCb,
        GiuliaAudio::ucStreamStopCb,
        GiuliaAudio::ucSetVolumeCb,
        GiuliaAudio::ucPushPcmCb,
        GiuliaAudio::ucGetStatsCb
    };
    int rc=gast_uc_dispatch(&uops,selector,inBuf,inLen,outBuf,outCap,outLen);
    IOLockUnlock(lock);
    return rc;
}

void GiuliaAudio::ucDetach(void *clientOwner)
{
    if(!lock) {
        return;
    }
    IOLockLock(lock);
    if(adspBridgeActive && adspBridgeOwner==clientOwner) {
        (void)bridgeStopLocked();
    }
    IOLockUnlock(lock);
}
#endif /* KERNEL */

void GiuliaAudio::runAdspBridgeStart()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1 || !firmwareVerified || !pack) {
        IOLog("GIULIA AUDIO ADSP BRIDGE: rejected debug=%d opt_in=%d fw_ok=%u writes=0\n",
            debug,adspOpt,(unsigned)firmwareVerified);
        return;
    }
#if defined(KERNEL)
    int rc=bridgeStartLocked(NULL,GAST_CHIME_GAIN_PCT,GSPF_CH_MASK_STEREO);
    if(rc!=GAST_OK) {
        IOLog("GIULIA AUDIO ADSP BRIDGE: start failed rc=%d adsp_running=%u\n",
            rc,(unsigned)(adspPas && adspPas->running));
    }
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP BRIDGE: unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::runAdspBridgeStop()
{
    int debug=0,adspOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    if(debug!=1 || adspOpt!=1) {
        IOLog("GIULIA AUDIO ADSP BRIDGE: stop rejected debug=%d opt_in=%d writes=0\n",debug,adspOpt);
        return;
    }
#if defined(KERNEL)
    (void)bridgeStopLocked();
    reportAdspStatus();
#else
    IOLog("GIULIA AUDIO ADSP BRIDGE: unavailable in host shim writes=0\n");
#endif
}

#if defined(KERNEL)
#define GAAP_SENSORS_RESUME_Q     16u
#define GAAP_SENSORS_DATA_LOG_MAX 8u
#define GAAP_SENSORS_POLL_MS      2000u
#define GAAP_SENSORS_SUID_POLL_MS 500u

struct gaap_sensors_data_rec {
    uint32_t src_node;
    uint32_t src_port;
    uint32_t qrtr_size;
    uint32_t qmi_len;
    uint32_t w0;
    uint32_t w1;
    uint16_t qmi_txn;
    uint16_t qmi_msg_id;
    uint8_t qmi_ctrl;
    uint8_t has_qmi;
    uint8_t _pad[2];
};

struct gaap_sensors_ctx {
    struct gssc_discovery_state disc;
    uint32_t resume_nodes[GAAP_SENSORS_RESUME_Q];
    uint32_t resume_ports[GAAP_SENSORS_RESUME_Q];
    uint32_t resume_head;
    uint32_t resume_tail;
    uint32_t resume_sent;
    uint32_t resume_dropped;
    uint32_t malformed_pkts;
    uint32_t data_rec_count;
    uint32_t qmi_rsp_ok;
    uint32_t qmi_rsp_err;
    uint32_t suid_ev_count;
    uint32_t sample_count;
    struct gaap_sensors_data_rec data_recs[GAAP_SENSORS_DATA_LOG_MAX];
    struct gssc_suid_event_result suid_evs[6];
    struct gssc_sensor_sample samples[8];
};

static void gaap_sensors_on_ipcrtr_packet(void *cookie, const uint8_t *pkt, size_t len)
{
    struct gaap_sensors_ctx *sc = (struct gaap_sensors_ctx *)cookie;
    struct gssc_qrtr_hdr hdr;
    int rc;
    if (!sc || !pkt || !len) {
        return;
    }
    gaap_zero(&hdr, sizeof(hdr));
    rc = gssc_feed_qrtr_packet(&sc->disc, pkt, len, &hdr);
    if (rc < 0) {
        sc->malformed_pkts++;
        return;
    }
    if (rc == 1) {
        uint32_t next = (sc->resume_tail + 1u) % GAAP_SENSORS_RESUME_Q;
        if (next != sc->resume_head) {
            sc->resume_nodes[sc->resume_tail] = hdr.src_node;
            sc->resume_ports[sc->resume_tail] = hdr.src_port;
            sc->resume_tail = next;
        } else {
            sc->resume_dropped++;
        }
    }
    if (hdr.type == GSSC_QRTR_TYPE_DATA) {
        struct gssc_qmi_client_rsp qrsp;
        if (gssc_decode_qmi_client_rsp(pkt, len, &qrsp) == 0) {
            if (qrsp.qmi_result == 0u && qrsp.qmi_error == 0u) {
                sc->qmi_rsp_ok++;
            } else {
                sc->qmi_rsp_err++;
            }
        }
        if (sc->suid_ev_count < 6u) {
            struct gssc_suid_event_result sev;
            if (gssc_decode_qmi_suid_ind(pkt, len, &sev) == 0) {
                sc->suid_evs[sc->suid_ev_count++] = sev;
            }
        }
        if (sc->sample_count < 8u) {
            struct gssc_sensor_sample samp;
            if (gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == 0) {
                sc->samples[sc->sample_count++] = samp;
            }
        }
    }
    if (hdr.type == GSSC_QRTR_TYPE_DATA && sc->data_rec_count < GAAP_SENSORS_DATA_LOG_MAX) {
        struct gaap_sensors_data_rec *rec = &sc->data_recs[sc->data_rec_count++];
        const uint8_t *pay = pkt + GSSC_QRTR_HDR_BYTES;
        rec->src_node = hdr.src_node;
        rec->src_port = hdr.src_port;
        rec->qrtr_size = hdr.size;
        if (hdr.size >= GSSC_QMI_HDR_BYTES) {
            rec->has_qmi = 1u;
            rec->qmi_ctrl = pay[0];
            rec->qmi_txn = gssc_rd16(pay + 1u);
            rec->qmi_msg_id = gssc_rd16(pay + 3u);
            rec->qmi_len = (uint32_t)gssc_rd16(pay + 5u);
            if (hdr.size >= GSSC_QMI_HDR_BYTES + 4u) {
                rec->w0 = gssc_rd32(pay + GSSC_QMI_HDR_BYTES);
            }
            if (hdr.size >= GSSC_QMI_HDR_BYTES + 8u) {
                rec->w1 = gssc_rd32(pay + GSSC_QMI_HDR_BYTES + 4u);
            }
        }
    }
}

static int gaap_sensors_flush_resume_tx(struct gat_transport *t, struct gaap_sensors_ctx *sc)
{
    while (sc->resume_head != sc->resume_tail) {
        uint8_t pkt[GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES];
        size_t plen = gssc_build_qrtr_resume_tx(
            pkt, sizeof(pkt),
            sc->resume_nodes[sc->resume_head],
            sc->resume_ports[sc->resume_head]);
        if (plen == 0u) {
            sc->resume_head = (sc->resume_head + 1u) % GAAP_SENSORS_RESUME_Q;
            continue;
        }
        int sr = gat_ipcrtr_send(t, pkt, plen);
        if (sr == GAT_OK) {
            sc->resume_head = (sc->resume_head + 1u) % GAAP_SENSORS_RESUME_Q;
            sc->resume_sent++;
        } else if (sr == GAT_WAIT) {
            return GAT_WAIT;
        } else {
            return sr;
        }
    }
    return GAT_OK;
}
#endif /* KERNEL */

void GiuliaAudio::runAdspSensors()
{
    int debug=0,adspOpt=0,mode=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_audio_adsp",&adspOpt,sizeof(adspOpt));
    PE_parse_boot_argn("giulia_audio",&mode,sizeof(mode));
    if(mode!=1 || debug!=1 || adspOpt!=1) {
        IOLog("GIULIA AUDIO SENSORS: rejected=gate audio=%d debug=%d opt_in=%d writes=0\n",
            mode,debug,adspOpt);
        return;
    }
#if defined(KERNEL)
    if(!adspPas || !adspPas->running || adspPas->quarantined ||
       !adspPas->smem_mapped || !adspPas->smem_prepared || adspPas->smp2p_fatal) {
        IOLog("GIULIA AUDIO SENSORS: rejected=adsp-not-running running=%u quar=%u smem=%u fatal=%u\n",
            (unsigned)(adspPas?adspPas->running:0u),
            (unsigned)(adspPas?adspPas->quarantined:0u),
            (unsigned)(adspPas?adspPas->smem_mapped:0u),
            (unsigned)(adspPas?adspPas->smp2p_fatal:0u));
        return;
    }
    if(adspBridgeActive || adspPas->tone_active) {
        IOLog("GIULIA AUDIO SENSORS: rejected=audio-stream-active bridge=%u tone=%u\n",
            (unsigned)adspBridgeActive,(unsigned)adspPas->tone_active);
        return;
    }
    struct gaap_sensors_ctx *sctx=(struct gaap_sensors_ctx *)IOMalloc(sizeof(*sctx));
    if(!sctx) {
        IOLog("GIULIA AUDIO SENSORS: rejected=no-memory\n");
        return;
    }
    bzero(sctx,sizeof(*sctx));

    struct gaap_ops ops=adspOps();
    struct gaap_transport_ctx tctx={&ops,adspPas,NULL};
    adspPas->transport.ops.packet=gaap_t_packet;
    adspPas->transport.ctx=&tctx;
    gat_ipcrtr_set_callback(&adspPas->transport,gaap_sensors_on_ipcrtr_packet,sctx);

    if(!adspPas->transport.rx.fifo) {
        volatile void *rx_ptr=NULL;
        size_t rx_bytes=0u;
        if(gat_smem_get(&adspPas->smem_part,GAT_SMEM_RX,&rx_ptr,&rx_bytes)==GAT_OK &&
           gat_attach_rx(&adspPas->transport,rx_ptr,rx_bytes)==GAT_OK) {
            adspPas->glink_rx_attached=1u;
            adspPas->glink_rx_bytes=(rx_bytes<=(size_t)UINT32_MAX)?(uint32_t)rx_bytes:0u;
        }
    }

    int rc=gat_start(&adspPas->transport);
    if(rc>=0) {
        rc=gat_ipcrtr_enable(&adspPas->transport);
    }

    uint8_t helloPkt[GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES];
    size_t helloLen=gssc_build_qrtr_hello(helloPkt,sizeof(helloPkt));
    bool helloSent=false;
    uint32_t elapsedMs=0u;
    uint32_t prevPkts=0u;
    uint32_t lastRxAt=0u;
    uint32_t suidSent=0u;

    for(uint32_t ms=0u;ms<GAAP_SENSORS_POLL_MS && rc>=0;ms++) {
        if(gaap_check_smp2p_fatal(&ops,adspPas)) {
            rc=GAAP_E_ADSP_FATAL;
            break;
        }
        int pr=gat_poll(&adspPas->transport,64u);
        if(pr<0) {
            adspPas->glink_last_err=pr;
            rc=pr;
            break;
        }
        if(gat_ipcrtr_ready(&adspPas->transport)) {
            int fr=gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
            if(fr<0) {
                adspPas->glink_last_err=fr;
                rc=fr;
                break;
            }
            if(!helloSent && helloLen>0u) {
                int sr=gat_ipcrtr_send(&adspPas->transport,helloPkt,helloLen);
                if(sr==GAT_OK) {
                    helloSent=true;
                    lastRxAt=ms;
                } else if(sr<0) {
                    adspPas->glink_last_err=sr;
                    rc=sr;
                    break;
                }
            }
        }
        if(sctx->disc.rx_packets!=prevPkts) {
            prevPkts=sctx->disc.rx_packets;
            lastRxAt=ms;
        }
        if(helloSent && sctx->disc.service_count>0u &&
           sctx->resume_head==sctx->resume_tail && ms>=lastRxAt+500u) {
            elapsedMs=ms+1u;
            break;
        }
        IOSleep(1);
        elapsedMs=ms+1u;
    }

    for(uint32_t i=0u;i<sctx->disc.service_count;i++) {
        const struct gssc_service_entry *e=&sctx->disc.services[i];
        IOLog("GIULIA AUDIO SENSORS: svc[%u]=0x%x inst=%u node=%u port=%u\n",
            (unsigned)i,(unsigned)e->service,(unsigned)e->instance,
            (unsigned)e->node,(unsigned)e->port);
    }

    if(rc>=0 && sctx->disc.sns_found && gat_ipcrtr_ready(&adspPas->transport)) {
        static const char *const sensorNames[3]={"accel","gyro","ambient_light"};
        for(uint32_t si=0u;si<3u && rc>=0;si++) {
            uint8_t reqPkt[256];
            size_t reqLen=gssc_build_suid_req_packet(
                reqPkt,sizeof(reqPkt),
                sctx->disc.sns_node,sctx->disc.sns_port,
                (uint16_t)(si+1u),sensorNames[si]);
            if(reqLen==0u) {
                continue;
            }
            bool sent=false;
            for(uint32_t w=0u;w<200u;w++) {
                if(gaap_check_smp2p_fatal(&ops,adspPas)) {
                    rc=GAAP_E_ADSP_FATAL;
                    break;
                }
                int pr=gat_poll(&adspPas->transport,64u);
                if(pr<0) {
                    adspPas->glink_last_err=pr;
                    rc=pr;
                    break;
                }
                int fr=gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
                if(fr<0) {
                    adspPas->glink_last_err=fr;
                    rc=fr;
                    break;
                }
                int sr=gat_ipcrtr_send(&adspPas->transport,reqPkt,reqLen);
                if(sr==GAT_OK) {
                    sent=true;
                    suidSent++;
                    break;
                }
                if(sr<0) {
                    adspPas->glink_last_err=sr;
                    rc=sr;
                    break;
                }
                IOSleep(1);
                elapsedMs++;
            }
            if(!sent || rc<0) {
                break;
            }
        }
        uint32_t prevData=sctx->disc.rx_data;
        uint32_t lastDataAt=0u;
        for(uint32_t ms=0u;ms<GAAP_SENSORS_SUID_POLL_MS && rc>=0;ms++) {
            if(gaap_check_smp2p_fatal(&ops,adspPas)) {
                rc=GAAP_E_ADSP_FATAL;
                break;
            }
            int pr=gat_poll(&adspPas->transport,64u);
            if(pr<0) {
                adspPas->glink_last_err=pr;
                rc=pr;
                break;
            }
            int fr=gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
            if(fr<0) {
                adspPas->glink_last_err=fr;
                rc=fr;
                break;
            }
            if(sctx->disc.rx_data!=prevData) {
                prevData=sctx->disc.rx_data;
                lastDataAt=ms;
            }
            if(sctx->disc.rx_data>=6u && sctx->resume_head==sctx->resume_tail &&
               ms>=lastDataAt+100u) {
                break;
            }
            IOSleep(1);
            elapsedMs++;
        }

        /* Wave 30D: if SUID indications resolved live sensors, run bounded
         * 10 Hz / on-change sample capture and unconditionally send DISABLE_REQ. */
        uint32_t subCount=0u;
        struct gssc_suid subSuids[3];
        uint16_t nextTxn=16u;
        for(uint32_t ei=0u;ei<sctx->suid_ev_count && subCount<3u && rc>=0;ei++) {
            const struct gssc_suid_event_result *sev=&sctx->suid_evs[ei];
            if(sev->suid_count==0u) {
                continue;
            }
            uint32_t isAls=(strcmp(sev->data_type,"ambient_light")==0)?1u:0u;
            uint8_t cfgPkt[256];
            size_t cfgLen=gssc_build_sensor_config_packet(
                cfgPkt,sizeof(cfgPkt),
                sctx->disc.sns_node,sctx->disc.sns_port,
                nextTxn++,&sev->suids[0],GSSC_F32_10HZ_BITS,isAls);
            if(cfgLen==0u) {
                continue;
            }
            for(uint32_t w=0u;w<150u;w++) {
                if(gaap_check_smp2p_fatal(&ops,adspPas)) {
                    rc=GAAP_E_ADSP_FATAL;
                    break;
                }
                int pr=gat_poll(&adspPas->transport,64u);
                if(pr<0) { adspPas->glink_last_err=pr; rc=pr; break; }
                int fr=gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
                if(fr<0) { adspPas->glink_last_err=fr; rc=fr; break; }
                int sr=gat_ipcrtr_send(&adspPas->transport,cfgPkt,cfgLen);
                if(sr==GAT_OK) {
                    subSuids[subCount++]=sev->suids[0];
                    break;
                }
                if(sr<0) { adspPas->glink_last_err=sr; rc=sr; break; }
                IOSleep(1);
                elapsedMs++;
            }
        }
        if(subCount>0u && rc>=0) {
            for(uint32_t ms=0u;ms<800u && rc>=0;ms++) {
                if(gaap_check_smp2p_fatal(&ops,adspPas)) {
                    rc=GAAP_E_ADSP_FATAL;
                    break;
                }
                int pr=gat_poll(&adspPas->transport,64u);
                if(pr<0) { adspPas->glink_last_err=pr; rc=pr; break; }
                int fr=gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
                if(fr<0) { adspPas->glink_last_err=fr; rc=fr; break; }
                if(sctx->sample_count>=subCount && sctx->resume_head==sctx->resume_tail) {
                    break;
                }
                IOSleep(1);
                elapsedMs++;
            }
            for(uint32_t di=0u;di<subCount && rc>=0;di++) {
                uint8_t disPkt[256];
                size_t disLen=gssc_build_disable_req_packet(
                    disPkt,sizeof(disPkt),
                    sctx->disc.sns_node,sctx->disc.sns_port,
                    nextTxn++,&subSuids[di]);
                if(disLen>0u) {
                    for(uint32_t w=0u;w<100u;w++) {
                        (void)gat_poll(&adspPas->transport,32u);
                        (void)gaap_sensors_flush_resume_tx(&adspPas->transport,sctx);
                        if(gat_ipcrtr_send(&adspPas->transport,disPkt,disLen)==GAT_OK) {
                            break;
                        }
                        IOSleep(1);
                        elapsedMs++;
                    }
                }
            }
        }
    }

    for(uint32_t i=0u;i<sctx->suid_ev_count;i++) {
        const struct gssc_suid_event_result *sev=&sctx->suid_evs[i];
        IOLog("GIULIA AUDIO SENSORS: suid[%u] type=%s count=%u lo=0x%llx hi=0x%llx\n",
            (unsigned)i,sev->data_type,(unsigned)sev->suid_count,
            (unsigned long long)(sev->suid_count>0u?sev->suids[0].lo:0u),
            (unsigned long long)(sev->suid_count>0u?sev->suids[0].hi:0u));
    }
    for(uint32_t i=0u;i<sctx->sample_count;i++) {
        const struct gssc_sensor_sample *sp=&sctx->samples[i];
        IOLog("GIULIA AUDIO SENSORS: sample[%u] suid=0x%llx/0x%llx ts=%llu st=%u n=%u milli=%d,%d,%d\n",
            (unsigned)i,(unsigned long long)sp->suid.lo,(unsigned long long)sp->suid.hi,
            (unsigned long long)sp->timestamp,(unsigned)sp->status,(unsigned)sp->value_count,
            (int)(sp->value_count>0u?sp->values_milli[0]:0),
            (int)(sp->value_count>1u?sp->values_milli[1]:0),
            (int)(sp->value_count>2u?sp->values_milli[2]:0));
    }
    for(uint32_t i=0u;i<sctx->data_rec_count;i++) {
        const struct gaap_sensors_data_rec *r=&sctx->data_recs[i];
        IOLog("GIULIA AUDIO SENSORS: data[%u] node=%u port=%u bytes=%u qmi=%u ctrl=0x%x txn=%u msg=0x%x len=%u w0=0x%x w1=0x%x\n",
            (unsigned)i,(unsigned)r->src_node,(unsigned)r->src_port,
            (unsigned)r->qrtr_size,(unsigned)r->has_qmi,(unsigned)r->qmi_ctrl,
            (unsigned)r->qmi_txn,(unsigned)r->qmi_msg_id,(unsigned)r->qmi_len,
            (unsigned)r->w0,(unsigned)r->w1);
    }
    IOLog("GIULIA AUDIO SENSORS: summary rc=%d ready=%u rcid=%u hello=%u rx=%u ctrl=%u data=%u svcs=%u sns=%u(node=%u,port=%u,inst=%u) servreg=%u rfsa=%u suid_sent=%u suid_evs=%u samples=%u qmi_rsp=%u/%u resume_tx=%u intents=%u ms=%u\n",
        rc,(unsigned)gat_ipcrtr_ready(&adspPas->transport),
        (unsigned)adspPas->transport.ipcrtr_rcid,(unsigned)helloSent,
        (unsigned)sctx->disc.rx_packets,(unsigned)sctx->disc.rx_ctrl,
        (unsigned)sctx->disc.rx_data,(unsigned)sctx->disc.service_count,
        (unsigned)sctx->disc.sns_found,(unsigned)sctx->disc.sns_node,
        (unsigned)sctx->disc.sns_port,(unsigned)sctx->disc.sns_instance,
        (unsigned)sctx->disc.servreg_found,(unsigned)sctx->disc.rfsa_found,
        (unsigned)suidSent,(unsigned)sctx->suid_ev_count,(unsigned)sctx->sample_count,
        (unsigned)sctx->qmi_rsp_ok,(unsigned)sctx->qmi_rsp_err,
        (unsigned)sctx->resume_sent,
        (unsigned)gat_ipcrtr_remote_intents(&adspPas->transport),
        (unsigned)elapsedMs);

    gat_ipcrtr_set_callback(&adspPas->transport,NULL,NULL);
    adspPas->transport.ctx=NULL;
    IOFree(sctx,sizeof(*sctx));
#else
    IOLog("GIULIA AUDIO SENSORS: unavailable in host shim writes=0\n");
#endif
}

void GiuliaAudio::report()
{
    const struct ga_platform *p=__atomic_load_n(&audioPlatform,__ATOMIC_ACQUIRE);
    IOLog("GIULIA AUDIO: runtime=1 firmware_verified=%u platform_registered=%u stage=%u boot_phase=%u result=%u backend=%d adsp_ready=%u spf_ready=%u playback_active=%u quarantined=%u playback_verified=0 hardware_verified=0\n",
        firmwareVerified,p!=NULL,runtime->stage,runtime->boot.phase,runtime->result,runtime->backend,
        (runtime->boot.running && !runtime->quarantined) || (adspPas && adspPas->running && !adspPas->quarantined),
        runtime->transport.spf_ready || (adspPas && adspPas->spf_ready),
        runtime->playback,runtime->quarantined || (adspPas && adspPas->quarantined));
    if(!p)IOLog("GIULIA AUDIO: blocker=native-platform-owner-missing power_icc_lease=0 pcm_graph_provider=0 speaker_i2c_provider=0\n");
}
void GiuliaAudio::run(unsigned command)
{
    if(command==6u) {reportAdspStatus();return;}
    if(command==7u) {runAdspStart();return;}
    if(command==8u) {runAdspStop();return;}
    if(command==9u) {runAdspSpf();return;}
    if(command==10u) {runAdspTone();return;}
    if(command==11u) {runAdspChime();return;}
    if(command==12u) {runAdspBridgeStart();return;}
    if(command==13u) {runAdspBridgeStop();return;}
    if(command==14u) {runAdspSensors();return;}
    const struct ga_platform *p=__atomic_load_n(&audioPlatform,__ATOMIC_ACQUIRE);
    if(command<=2u) {
        if(command==2u && p)IOLog("GIULIA AUDIO: boot_prerequisites=%d pcm_provider_ready=%d checks_only=1\n",
            p->ops.boot.prerequisites(p->ops.boot.cookie),p->ops.pcm_available(p->ops.cookie));
        report();return;
    }
    if(!p || !firmwareVerified) {report();return;}
    /* Pin the coordinator, immutable pack and provider for uncertain secure
     * operations. Neither service stop nor a terminal retry revokes ownership. */
    if(!pinned){retain();pinned=true;}
    int result=GAR_ARGUMENT;
    if(command==3u)result=gar_start(&p->ops,runtime,pack,packBytes);
    else if(command==4u)result=gar_stop(&p->ops,runtime);
    else if(command==5u) {
        /* Bounded low-level test; no sound until provider confirms calibrated
         * PCM/MI2S and the amp engine verifies both physical chips/trim. */
        const size_t bytes=12000u*8u;
        int32_t *pcm=(int32_t *)IOMalloc(bytes);
        if(pcm) {
            for(unsigned i=0;i<12000;i++) {
                /* 1kHz triangle, peak -48dBFS, 24 valid bits left-aligned. */
                int v=(int)(i%48);v=v<24?v:48-v;
                pcm[2*i]=pcm[2*i+1]=(v-12)*699136;
            }
            result=gar_play(&p->ops,runtime,p->sipa,p->sipa_bytes,pcm,bytes);
            /* pcm_write's contract consumes/copies this input synchronously;
             * its provider separately retains all in-flight DMA backing. */
            IOFree(pcm,bytes);
        }
    }
    IOLog("GIULIA AUDIO: request=%u completed_result=%d device_test_verified=0\n",command,result);report();
}
void GiuliaAudio::worker(void *cookie,wait_result_t)
{
    GiuliaAudio *s=(GiuliaAudio *)cookie;IOLockLock(s->lock);
    while(!s->stopping) {
        const struct ga_platform *p=__atomic_load_n(&audioPlatform,__ATOMIC_ACQUIRE);
        if(p && s->runtime->stage==GAR_SPF_READY && !s->runtime->quarantined) {
            int e=p->ops.ipc_poll(p->ops.cookie,&s->runtime->transport);
            if(e<0 || !s->runtime->transport.spf_ready) {
                gar_fail(s->runtime,GAR_TRANSPORT,e);s->report();
            }
        }
        unsigned command=__atomic_exchange_n(&audioRequest,0u,__ATOMIC_ACQ_REL);
        if(command)s->run(command);
#if defined(KERNEL)
        if(s->adspBridgeActive)s->pumpAdspBridgeLocked();
#endif
        IOLockUnlock(s->lock);IOSleep(10);IOLockLock(s->lock);
    }
#if defined(KERNEL)
    if(s->adspBridgeActive)(void)s->bridgeStopLocked();
#endif
    s->workerRunning=false;IOLockWakeup(s->lock,&s->workerRunning,false);IOLockUnlock(s->lock);
    s->release();thread_terminate(current_thread());
}
bool GiuliaAudio::start(IOService *provider)
{
    if(!IOService::start(provider))return false;
    unsigned expected=0u;
    if(!__atomic_compare_exchange_n(&audioOwner,&expected,1u,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return false;
    terminalOwner=true;
    int mode=0;PE_parse_boot_argn("giulia_audio",&mode,sizeof(mode));
    if(mode!=1){IOLog("GIULIA AUDIO: compiled runtime disabled; use giulia_audio=1 for preparation\n");return true;}
    if(!loadFirmware()) {IOLog("GIULIA AUDIO: pinned firmware validation failed; device_writes=0\n");return true;}
    thread_t thread;workerRunning=true;retain();
    if(kernel_thread_start(worker,this,&thread)!=KERN_SUCCESS) {workerRunning=false;release();return false;}
    thread_deallocate(thread);__atomic_store_n(&audioOnline,1u,__ATOMIC_RELEASE);
#if defined(KERNEL)
    setProperty(kIOUserClientClassKey,"GiuliaAudioUserClient");
#endif
    registerService();report();return true;
}
void GiuliaAudio::stop(IOService *provider)
{
    if(terminalOwner){__atomic_store_n(&audioClosing,1u,__ATOMIC_RELEASE);__atomic_store_n(&audioOnline,0u,__ATOMIC_RELEASE);}
    IOLockLock(lock);stopping=true;
    while(workerRunning)IOLockSleep(lock,&workerRunning,THREAD_UNINT);
    IOLockUnlock(lock);
    if(pinned)IOLog("GIULIA AUDIO: runtime resources retained until reboot; teardown not assumed\n");
    IOService::stop(provider);
}
void GiuliaAudio::free()
{
#if defined(KERNEL)
    if(!pinned) {
        (void)bridgeStopLocked();
        if(adspStream){IOFree(adspStream,sizeof(*adspStream));adspStream=NULL;}
        OSSafeReleaseNULL(adspBridgeRingMem);
        (void)adspToneI2sPinsSet(this,0u);
        (void)adspToneSmmuUnmap(this,NULL,NULL);
        OSSafeReleaseNULL(adspToneDmaMem);
        gaap_kernel_amp_unmap(&adspAmpCtx);
        OSSafeReleaseNULL(adspMetaMem[1]);
        OSSafeReleaseNULL(adspMetaMem[0]);
        OSSafeReleaseNULL(adspSmemMap);
        OSSafeReleaseNULL(adspSmemDesc);
        releaseAdspMmio();
    }
#endif
    OSSafeReleaseNULL(firmwareMap);OSSafeReleaseNULL(firmwareMemory);
    if(adspPas)IOFree(adspPas,sizeof(*adspPas));
    if(runtime)IOFree(runtime,sizeof(*runtime));
    if(lock)IOLockFree(lock);
    IOService::free();
}

#if defined(KERNEL)
static IOReturn gastStatusToIOReturn(int rc)
{
    switch(rc) {
    case GAST_OK:          return kIOReturnSuccess;
    case GAST_E_INVAL:     return kIOReturnBadArgument;
    case GAST_E_NOT_READY: return kIOReturnNotReady;
    case GAST_E_BUSY:      return kIOReturnBusy;
    case GAST_E_GAIN_CAP:  return kIOReturnBadArgument;
    case GAST_E_FULL:      return kIOReturnNoSpace;
    case GAST_E_IO:        return kIOReturnIOError;
    case GAST_E_FAULT:     return kIOReturnDeviceError;
    case GAST_E_UNSUP:     return kIOReturnUnsupported;
    default:               return kIOReturnError;
    }
}

class GiuliaAudioUserClient : public IOUserClient {
    OSDeclareDefaultStructors(GiuliaAudioUserClient)
    GiuliaAudio *audioProvider;
    IOLock *clientLock;
    uint8_t *scratchIn;
    bool clientReady;
    void teardownClient();
    IOReturn dispatchLocked(uint32_t selector,IOExternalMethodArguments *args);
public:
    using IOUserClient::initWithTask;
    bool initWithTask(task_t owningTask,void *securityID,UInt32 type) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn clientClose() override;
    void free() override;
    using IOUserClient::clientMemoryForType;
    IOReturn clientMemoryForType(UInt32 type,IOOptionBits *options,
                                 IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector,IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *dispatch,OSObject *target,
                            void *reference) override;
};
static_assert(sizeof(GiuliaAudioUserClient)<=4096u,"GiuliaAudioUserClient exceeds 4 KiB");
OSDefineMetaClassAndStructors(GiuliaAudioUserClient,IOUserClient)

bool GiuliaAudioUserClient::initWithTask(task_t owningTask,void *securityID,UInt32 type)
{
    audioProvider=NULL;
    clientLock=NULL;
    scratchIn=NULL;
    clientReady=false;
    return type==0 && IOUserClient::initWithTask(owningTask,securityID,type);
}

bool GiuliaAudioUserClient::start(IOService *provider)
{
    if(!IOUserClient::start(provider))
        return false;
    audioProvider=OSDynamicCast(GiuliaAudio,provider);
    if(!audioProvider)
        return false;
    clientLock=IOLockAlloc();
    scratchIn=(uint8_t *)IOMalloc(2048u);
    if(!clientLock || !scratchIn) {
        if(scratchIn){IOFree(scratchIn,2048u);scratchIn=NULL;}
        if(clientLock){IOLockFree(clientLock);clientLock=NULL;}
        audioProvider=NULL;
        return false;
    }
    clientReady=true;
    IOLog("GIULIA AUDIO UC: open abi=%u ring_bytes=%u max_gain=%u%%\n",
        (unsigned)GAST_ABI_VERSION,(unsigned)GAST_RING_SHM_BYTES,(unsigned)GAST_MAX_GAIN_PCT);
    return true;
}

void GiuliaAudioUserClient::teardownClient()
{
    if(!clientLock)
        return;
    IOLockLock(clientLock);
    if(clientReady && audioProvider) {
        audioProvider->ucDetach(this);
    }
    clientReady=false;
    IOLockUnlock(clientLock);
}

IOReturn GiuliaAudioUserClient::clientClose()
{
    teardownClient();
    terminate();
    return kIOReturnSuccess;
}

void GiuliaAudioUserClient::stop(IOService *provider)
{
    teardownClient();
    audioProvider=NULL;
    IOUserClient::stop(provider);
}

void GiuliaAudioUserClient::free()
{
    teardownClient();
    if(scratchIn){IOFree(scratchIn,2048u);scratchIn=NULL;}
    if(clientLock){IOLockFree(clientLock);clientLock=NULL;}
    audioProvider=NULL;
    IOUserClient::free();
}

IOReturn GiuliaAudioUserClient::clientMemoryForType(UInt32 type,IOOptionBits *options,
                                                    IOMemoryDescriptor **memory)
{
    if(!memory)
        return kIOReturnBadArgument;
    *memory=NULL;
    if(type!=0u)
        return kIOReturnNotFound;
    if(!clientLock)
        return kIOReturnNotReady;
    IOLockLock(clientLock);
    IOReturn ret=kIOReturnNotReady;
    if(clientReady && audioProvider) {
        ret=audioProvider->ucCopyRingMemory(memory);
        if(ret==kIOReturnSuccess && options) {
            *options=0u;
        }
    }
    IOLockUnlock(clientLock);
    return ret;
}

IOReturn GiuliaAudioUserClient::dispatchLocked(uint32_t selector,IOExternalMethodArguments *args)
{
    if(!args)
        return kIOReturnBadArgument;
    size_t directOutCap=args->structureOutputSize;
    args->structureOutputSize=0;
    if(!clientReady || !audioProvider || !scratchIn)
        return kIOReturnNotReady;
    if(!gast_uc_selector_valid(selector))
        return kIOReturnUnsupported;
    if(args->scalarInputCount || args->scalarOutputCount)
        return kIOReturnBadArgument;

    uint8_t outBuf[sizeof(struct gast_uc_info_rsp)];
    static_assert(sizeof(outBuf)>=sizeof(struct gast_uc_push_rsp) &&
                  sizeof(outBuf)>=sizeof(struct gast_uc_stats_rsp),
                  "outBuf must hold every Audio UABI response");

    size_t inLen=args->structureInputDescriptor ?
                 (size_t)args->structureInputDescriptor->getLength() :
                 (size_t)args->structureInputSize;
    size_t outCap=args->structureOutputDescriptor ?
                  (size_t)args->structureOutputDescriptor->getLength() :
                  directOutCap;
    if(inLen>2048u || outCap>sizeof(outBuf))
        return kIOReturnBadArgument;
    if(inLen>0u) {
        if(args->structureInputDescriptor) {
            if(args->structureInputDescriptor->readBytes(0,scratchIn,inLen)!=inLen)
                return kIOReturnBadArgument;
        } else {
            if(!args->structureInput)
                return kIOReturnBadArgument;
            memcpy(scratchIn,args->structureInput,inLen);
        }
    }
    if(outCap>0u && !args->structureOutputDescriptor && !args->structureOutput)
        return kIOReturnBadArgument;

    size_t outUsed=0u;
    int rc=audioProvider->ucDispatch(this,selector,
                                     inLen?scratchIn:NULL,inLen,
                                     outCap?outBuf:NULL,outCap,&outUsed);
    if(outUsed>0u) {
        if(outUsed>outCap)
            return kIOReturnBadArgument;
        if(args->structureOutputDescriptor) {
            if(args->structureOutputDescriptor->writeBytes(0,outBuf,outUsed)!=outUsed)
                return kIOReturnBadArgument;
        } else {
            memcpy(args->structureOutput,outBuf,outUsed);
        }
        args->structureOutputSize=(uint32_t)outUsed;
    }
    return gastStatusToIOReturn(rc);
}

IOReturn GiuliaAudioUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *args,
                                               IOExternalMethodDispatch *dispatch,OSObject *target,
                                               void *reference)
{
    (void)dispatch;(void)target;(void)reference;
    if(!clientLock) {
        if(args)args->structureOutputSize=0;
        return kIOReturnNotReady;
    }
    IOLockLock(clientLock);
    IOReturn ret=dispatchLocked(selector,args);
    IOLockUnlock(clientLock);
    return ret;
}

IOReturn GiuliaAudio::newUserClient(task_t owningTask,void *securityID,UInt32 type,
                                    IOUserClient **handler)
{
    if(type!=0 || !handler)
        return kIOReturnBadArgument;
    GiuliaAudioUserClient *client=OSTypeAlloc(GiuliaAudioUserClient);
    if(!client)
        return kIOReturnNoMemory;
    if(!client->initWithTask(owningTask,securityID,type)) {
        client->release();
        return kIOReturnBadArgument;
    }
    if(!client->attach(this)) {
        client->release();
        return kIOReturnUnsupported;
    }
    if(!client->start(this)) {
        client->detach(this);
        client->release();
        return kIOReturnUnsupported;
    }
    *handler=client;
    return kIOReturnSuccess;
}
#endif /* KERNEL */
#endif
