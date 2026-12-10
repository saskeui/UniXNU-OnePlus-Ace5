/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * One serialized modem owner shared by terminal and future proven Apple ABI
 * adapters. Native providers execute operations; this service owns all state.
 * Also hosts the double-gated opt-in SM8650 MPSS PAS 38+4 bring-up engine with
 * permanent UFS LUN 5 read-only enforcement (physical_lun5_writes == 0).
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#if defined(KERNEL)
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#endif
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif
#ifndef UINT32_MAX
#define UINT32_MAX (~(uint32_t)0)
#endif
#include "giulia_modem_platform.h"
#include "giulia_modem_build.h"
#include "giulia_modem_runtime.h"
#include "giulia_modem_mpss_pas.h"
#include "../common/giulia_sha256.h"
#if defined(KERNEL)
#include "../platform/giulia_platform_resources.h"
#endif

extern "C" const char *giulia_platform_resources_identity(void);
extern "C" int gpr_global_initialize(void);
static const struct gmp_platform *modemPlatform;
static unsigned modemOwner,modemOnline;

extern "C" int giulia_modem_platform_register(const struct gmp_platform *p)
{
    if(!p || p->abi!=GMP_ABI || p->bytes!=sizeof(*p) || p->source!=GMP_NATIVE ||
       !p->submit || !p->poll || !p->deliver_packet)return 0;
    const struct gmp_platform *expected=NULL;
    return __atomic_compare_exchange_n(&modemPlatform,&expected,p,0,
                                      __ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

#if defined(KERNEL)
extern "C" uint64_t gPhysBase,gPhysSize;

struct gmmp_k_ro_smem_ctx {
    uintptr_t base;
    uint32_t bytes;
};

struct gmmp_k_ro_ipcc_ctx {
    uintptr_t ipcc_base;
    uintptr_t hwl_base;
};

struct gmmp_k_qmp_ctx {
    uintptr_t ram;
    uintptr_t ipcc;
    uint64_t epoch;
    struct gpr_token qmp_token;
    struct gpr_token ipcc_token;
    unsigned qmp_claimed;
    unsigned ipcc_claimed;
    unsigned qmp_retained;
};

static int gmmp_k_ro_smem_read(void *cookie,uint32_t offset,void *dst,uint32_t bytes)
{
    const struct gmmp_k_ro_smem_ctx *ctx=(const struct gmmp_k_ro_smem_ctx *)cookie;
    if(!ctx || !ctx->base || !dst || offset>ctx->bytes || bytes>ctx->bytes-offset) {
        return -1;
    }
    uint8_t *out=(uint8_t *)dst;
    uint32_t pos=0u;
    while(pos<bytes) {
        uint32_t cur=offset+pos;
        uint32_t aligned=cur & ~3u;
        uint32_t lane=cur & 3u;
        if(aligned>ctx->bytes-4u) {
            return -1;
        }
#if defined(__aarch64__)
        uint32_t word=gmmp_aarch64_mmio_read32(ctx->base,aligned);
#else
        uint32_t word=*(const volatile uint32_t *)(ctx->base+(uintptr_t)aligned);
#endif
        while(lane<4u && pos<bytes) {
            out[pos++]=(uint8_t)((word >> (lane*8u)) & 0xffu);
            lane++;
        }
    }
    return 0;
}

static void gmmp_k_ro_barrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#endif
}

static int gmmp_k_ro_ipcc_read32(void *cookie,uint32_t offset,uint32_t *val)
{
    const struct gmmp_k_ro_ipcc_ctx *ctx=(const struct gmmp_k_ro_ipcc_ctx *)cookie;
    if(!ctx || !ctx->ipcc_base || !val || (offset & 3u)!=0u || offset>=GSPP_IPCC_MPROC_BYTES) {
        return -1;
    }
#if defined(__aarch64__)
    *val=gmmp_aarch64_mmio_read32(ctx->ipcc_base,offset);
#else
    *val=*(const volatile uint32_t *)(ctx->ipcc_base+(uintptr_t)offset);
#endif
    return 0;
}

static int gmmp_k_ro_hwl_read32(void *cookie,uint32_t *val)
{
    const struct gmmp_k_ro_ipcc_ctx *ctx=(const struct gmmp_k_ro_ipcc_ctx *)cookie;
    if(!ctx || !ctx->hwl_base || !val) {
        return -1;
    }
#if defined(__aarch64__)
    *val=gmmp_aarch64_mmio_read32(ctx->hwl_base,0u);
#else
    *val=*(const volatile uint32_t *)(ctx->hwl_base);
#endif
    return 0;
}

static uint32_t gmmp_k_qmp_read32(void *cookie,uint32_t off)
{
    const struct gmmp_k_qmp_ctx *c=(const struct gmmp_k_qmp_ctx *)cookie;
#if defined(__aarch64__)
    return gmmp_aarch64_mmio_read32(c->ram,off);
#else
    return *(const volatile uint32_t *)(c->ram+(uintptr_t)off);
#endif
}

static void gmmp_k_qmp_write32(void *cookie,uint32_t off,uint32_t v)
{
    const struct gmmp_k_qmp_ctx *c=(const struct gmmp_k_qmp_ctx *)cookie;
#if defined(__aarch64__)
    gmmp_aarch64_mmio_write32(c->ram,off,v);
#else
    *(volatile uint32_t *)(c->ram+(uintptr_t)off)=v;
#endif
}

static void gmmp_k_qmp_barrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static void gmmp_k_qmp_kick(void *cookie)
{
    const struct gmmp_k_qmp_ctx *c=(const struct gmmp_k_qmp_ctx *)cookie;
#if defined(__aarch64__)
    gmmp_aarch64_mmio_write32(c->ipcc,0x0cu,QPT_DOORBELL_VALUE);
#else
    *(volatile uint32_t *)(c->ipcc+0x0cu)=QPT_DOORBELL_VALUE;
#endif
}

static uint64_t gmmp_k_qmp_now_us(void *cookie)
{
    (void)cookie;
    uint64_t ns=0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
    return ns/1000ULL;
}

static void gmmp_k_qmp_delay_us(void *cookie,unsigned us)
{
    (void)cookie;
    if(us>=1000u) {
        IOSleep(us/1000u);
    } else {
        IODelay(us);
    }
}

static int gmmp_k_qmp_claim(void *cookie,const void *lease)
{
    struct gmmp_k_qmp_ctx *c=(struct gmmp_k_qmp_ctx *)cookie;
    (void)lease;
    if(c->qmp_retained || gpr_global_initialize()!=GPR_OK) {
        return 0;
    }
    if(gpr_global_open_epoch(c,c->epoch)!=GPR_OK) {
        return 0;
    }
    const struct gpr_key ipcc_key={GPR_IPCC,GPR_IPCC_MPROC_DOMAIN,0u,0u,
                                   UINT64_C(0x406000),UINT64_C(0x1000)};
    const struct gpr_key qmp_key={GPR_QMP,0u,0u,0u,
                                  (uint64_t)QPT_MSGRAM_PA,(uint64_t)QPT_MSGRAM_BYTES};
    if(gpr_global_claim(&ipcc_key,c,c->epoch,GPR_IPCC_SHARED_ROUTE,0ULL,&c->ipcc_token)!=GPR_OK) {
        (void)gpr_global_retire_epoch(c,c->epoch);
        return 0;
    }
    c->ipcc_claimed=1u;
    if(gpr_global_claim(&qmp_key,c,c->epoch,0u,0ULL,&c->qmp_token)!=GPR_OK) {
        (void)gpr_global_release(&c->ipcc_token,c,c->epoch);
        c->ipcc_claimed=0u;
        (void)gpr_global_retire_epoch(c,c->epoch);
        return 0;
    }
    c->qmp_claimed=1u;
    return 1;
}

static int gmmp_k_qmp_owns(void *cookie,const void *lease)
{
    const struct gmmp_k_qmp_ctx *c=(const struct gmmp_k_qmp_ctx *)cookie;
    (void)lease;
    return c->qmp_claimed && c->ipcc_claimed &&
           gpr_global_owns(&c->qmp_token,c,c->epoch) &&
           gpr_global_owns(&c->ipcc_token,c,c->epoch);
}

static void gmmp_k_qmp_release(void *cookie,const void *lease)
{
    struct gmmp_k_qmp_ctx *c=(struct gmmp_k_qmp_ctx *)cookie;
    (void)lease;
    if(c->qmp_retained) {
        return;
    }
    if(c->qmp_claimed) {
        (void)gpr_global_release(&c->qmp_token,c,c->epoch);
        c->qmp_claimed=0u;
    }
    if(c->ipcc_claimed) {
        (void)gpr_global_release(&c->ipcc_token,c,c->epoch);
        c->ipcc_claimed=0u;
    }
    (void)gpr_global_retire_epoch(c,c->epoch);
}
#endif /* KERNEL */

struct gm_packet {
    struct gmr_identity id;
    size_t bytes;
    uint8_t payload[GMR_PAYLOAD];
};
struct gm_service_buffers {
    struct gmr_runtime runtime;
    struct gmr_command commands[16];
    struct gmr_action actions[GMR_PENDING],action;
    struct gmr_event event;
    struct gmr_snapshot snapshot;
    struct gm_packet packets[16],packet;
    struct gmmp_state mpss_pas;
    struct gmmp_ro_snapshot mpss_ro;
    struct gml5_store lun5_store;
    unsigned packet_head,packet_count;
    unsigned command_head,command_count,action_head,action_count,start_requested;
    unsigned mpss_request; /* 0=none, 1=start, 2=stop */
};

class GiuliaModem : public IOService {
    OSDeclareDefaultStructors(GiuliaModem)
    IOLock *lock;
    struct gm_service_buffers *b;
    const void *mpssPack;
    size_t mpssPackBytes;
    uint64_t mpssPackPhys;
    uint8_t mpssPackSha256[32];
    bool mpssPackVerified,mpssOpActive;
#if defined(KERNEL)
    IOBufferMemoryDescriptor *mpssMetaMem[GMMP_IMAGES];
    IOMemoryDescriptor *mpssSmemDesc;
    IOMemoryMap *mpssSmemMap;
    IOMemoryDescriptor *mpssIpccDesc;
    IOMemoryMap *mpssIpccMap;
    IOMemoryDescriptor *mpssHwlDesc;
    IOMemoryMap *mpssHwlMap;
    struct gmmp_k_qmp_ctx mpssQmpCtx;
    uint64_t mpssQmpEpoch;
    struct gpr_token mpssIpccTokens[2];
    uint64_t mpssIpccEpoch;
    bool mpssIpccBrokerClaimed;
    uint8_t mpssIpccOwnerTag;
#endif
    bool workerRunning,closing,pinned,ownsTerminal,autoAttempted;
    int mode;
    static int enqueueAction(void *,const struct gmr_action *);
    static int enqueuePacket(void *,const struct gmr_identity *,const uint8_t *,size_t);
    static void worker(void *,wait_result_t);
    void reportLocked();
    void tickLocked();
    void executeLocked();
    void reportMpssStatus();
    void runMpssStart();
    void runMpssStop();
#if defined(KERNEL)
    void fillMpssMemmap(struct gmmp_memmap *);
    bool ensureMpssMmioMapped();
    void releaseMpssMmio();
    bool claimMpssIpccBroker();
    void releaseMpssIpccBroker();
    static int mpssVerifyPack(void *,const void *,size_t);
    static int mpssSmcCall(void *,struct ggs_regs *);
    static int mpssDelayMs(void *,unsigned);
    static int mpssDelayUs(void *,unsigned);
    static int mpssMetaAlloc(void *,unsigned,const void *,size_t,uint64_t *);
    static void mpssMetaFree(void *,unsigned);
    static int mpssCarveoutWrite(void *,uint64_t,const void *,size_t);
    static volatile uint8_t *mpssSmemMapFn(void *,uint64_t,size_t);
    static void mpssSmemUnmapFn(void *,volatile uint8_t *,size_t);
    static int mpssMmioRead32(void *,uint64_t,uint32_t *);
    static int mpssMmioWrite32(void *,uint64_t,uint32_t);
    static void mpssBarrier(void *);
    static int mpssAopLoadState(void *,unsigned);
    static void mpssCheckpoint(void *,const char *,uint32_t,uint32_t);
    struct gmmp_ops mpssOps();
#endif
public:
    bool init(OSDictionary *dictionary=NULL) override;
    bool start(IOService *) override;
    void stop(IOService *) override;
    void free() override;
    int submit(const struct gmr_command *);
    int snapshot(struct gmr_snapshot *);
    int registerMpssPack(const void *,size_t,uint64_t,const uint8_t [32]);
    int terminal(const char *);
};
OSDefineMetaClassAndStructors(GiuliaModem,IOService)
static GiuliaModem *modemService;

bool GiuliaModem::init(OSDictionary *dictionary)
{
    lock=NULL;b=NULL;
    mpssPack=NULL;mpssPackBytes=0u;mpssPackPhys=0ULL;
    bzero(mpssPackSha256,sizeof(mpssPackSha256));
    mpssPackVerified=mpssOpActive=false;
#if defined(KERNEL)
    mpssMetaMem[0]=NULL;mpssMetaMem[1]=NULL;
    mpssSmemDesc=NULL;mpssSmemMap=NULL;
    mpssIpccDesc=NULL;mpssIpccMap=NULL;
    mpssHwlDesc=NULL;mpssHwlMap=NULL;
    bzero(&mpssQmpCtx,sizeof(mpssQmpCtx));
    mpssQmpEpoch=1ULL;
    bzero(mpssIpccTokens,sizeof(mpssIpccTokens));
    mpssIpccEpoch=1ULL;
    mpssIpccBrokerClaimed=false;
    mpssIpccOwnerTag=1u;
#endif
    workerRunning=closing=pinned=ownsTerminal=autoAttempted=false;mode=0;
    if(!IOService::init(dictionary))return false;
    if(gpr_global_initialize()!=0)return false;
    lock=IOLockAlloc();b=(struct gm_service_buffers *)IOMalloc(sizeof(*b));
    if(!lock || !b)return false;
    bzero(b,sizeof(*b));
    gml5_guard_init(&b->lun5_store.guard);
    b->lun5_store.physical_lun5_writes=0ULL;
    struct gmr_ops ops={};ops.ctx=this;ops.submit=enqueueAction;ops.packet=enqueuePacket;
    return gmr_init(&b->runtime,&ops)==GMR_OK;
}

int GiuliaModem::registerMpssPack(const void *pack,size_t bytes,uint64_t phys,
    const uint8_t expected_sha256[32])
{
    if(!pack || !expected_sha256 || bytes<GMMP_PAGE || bytes>GMMP_MAX_PACK_BYTES) {
        return GMMP_E_ARG;
    }
    unsigned char digest[32];
    gwh_sha256(pack,bytes,digest);
    if(!gwh_equal(digest,expected_sha256)) {
        return GMMP_E_PIN;
    }
    struct gmmp_plan *plan=(struct gmmp_plan *)IOMalloc(sizeof(*plan));
    if(!plan) {
        return GMMP_E_ARG;
    }
    int vrc=gmmp_validate_pack(pack,bytes,plan);
    IOFree(plan,sizeof(*plan));
    if(vrc!=GMMP_OK) {
        return vrc;
    }
    IOLockLock(lock);
    if(mpssOpActive || b->mpss_pas.running) {
        IOLockUnlock(lock);
        return GMMP_E_STATE;
    }
    mpssPack=pack;
    mpssPackBytes=bytes;
    mpssPackPhys=phys;
    memcpy(mpssPackSha256,expected_sha256,sizeof(mpssPackSha256));
    mpssPackVerified=true;
    IOLockUnlock(lock);
    return GMMP_OK;
}

#if defined(KERNEL)
void GiuliaModem::fillMpssMemmap(struct gmmp_memmap *mm)
{
    gmmp_zero(mm,sizeof(*mm));
    mm->xnu_ram_base=(uint64_t)gPhysBase;
    mm->xnu_ram_bytes=(uint64_t)gPhysSize;
    if(PE_state.video.v_baseAddr!=0 &&
       PE_state.video.v_baseAddr<UINT64_C(0x100000000) &&
       PE_state.video.v_height!=0 && PE_state.video.v_rowBytes!=0) {
        mm->fb_base=(uint64_t)PE_state.video.v_baseAddr;
        mm->fb_bytes=(uint64_t)PE_state.video.v_height*(uint64_t)PE_state.video.v_rowBytes;
    }
    if(mpssPackPhys!=0ULL && mpssPackBytes!=0u) {
        mm->extra[0].phys=mpssPackPhys;
        mm->extra[0].bytes=(uint64_t)mpssPackBytes;
        mm->extra_count=1u;
    }
}

bool GiuliaModem::ensureMpssMmioMapped()
{
    if(!mpssIpccDesc) {
        mpssIpccDesc=IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GMMP_IPCC_MPROC_PHYS,(IOByteCount)GSPP_IPCC_MPROC_BYTES,
            kIODirectionInOut);
        mpssIpccMap=mpssIpccDesc?mpssIpccDesc->map(kIOMapInhibitCache):NULL;
    }
    if(!mpssHwlDesc) {
        mpssHwlDesc=IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)GMMP_MUTEX_PHYS,(IOByteCount)0x1000u,kIODirectionInOut);
        mpssHwlMap=mpssHwlDesc?mpssHwlDesc->map(kIOMapInhibitCache):NULL;
    }
    if(!mpssIpccMap || mpssIpccMap->getVirtualAddress()==0 ||
       !mpssHwlMap || mpssHwlMap->getVirtualAddress()==0) {
        releaseMpssMmio();
        return false;
    }
    return true;
}

void GiuliaModem::releaseMpssMmio()
{
    OSSafeReleaseNULL(mpssHwlMap);
    OSSafeReleaseNULL(mpssHwlDesc);
    OSSafeReleaseNULL(mpssIpccMap);
    OSSafeReleaseNULL(mpssIpccDesc);
}

bool GiuliaModem::claimMpssIpccBroker()
{
    if(mpssIpccBrokerClaimed) {
        return true;
    }
    if(gpr_global_initialize()!=GPR_OK) {
        return false;
    }
    uint64_t ep=mpssIpccEpoch++;
    if(gpr_global_open_epoch(&mpssIpccOwnerTag,ep)!=GPR_OK) {
        return false;
    }
    const struct gpr_key k0={GPR_IPCC,GPR_IPCC_MPROC_DOMAIN,2u,0u,
                             GMMP_IPCC_MPROC_PHYS,(uint64_t)GSPP_IPCC_MPROC_BYTES};
    const struct gpr_key k2={GPR_IPCC,GPR_IPCC_MPROC_DOMAIN,2u,2u,
                             GMMP_IPCC_MPROC_PHYS,(uint64_t)GSPP_IPCC_MPROC_BYTES};
    if(gpr_global_claim(&k0,&mpssIpccOwnerTag,ep,0u,0ULL,&mpssIpccTokens[0])!=GPR_OK) {
        (void)gpr_global_retire_epoch(&mpssIpccOwnerTag,ep);
        return false;
    }
    if(gpr_global_claim(&k2,&mpssIpccOwnerTag,ep,0u,0ULL,&mpssIpccTokens[1])!=GPR_OK) {
        (void)gpr_global_release(&mpssIpccTokens[0],&mpssIpccOwnerTag,ep);
        (void)gpr_global_retire_epoch(&mpssIpccOwnerTag,ep);
        return false;
    }
    mpssIpccEpoch=ep;
    mpssIpccBrokerClaimed=true;
    return true;
}

void GiuliaModem::releaseMpssIpccBroker()
{
    if(!mpssIpccBrokerClaimed) {
        return;
    }
    (void)gpr_global_release(&mpssIpccTokens[1],&mpssIpccOwnerTag,mpssIpccEpoch);
    (void)gpr_global_release(&mpssIpccTokens[0],&mpssIpccOwnerTag,mpssIpccEpoch);
    (void)gpr_global_retire_epoch(&mpssIpccOwnerTag,mpssIpccEpoch);
    mpssIpccEpoch++;
    mpssIpccBrokerClaimed=false;
}

int GiuliaModem::mpssVerifyPack(void *cookie,const void *data,size_t bytes)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || !s->mpssPackVerified || !data || data!=s->mpssPack || bytes!=s->mpssPackBytes) {
        return 0;
    }
    unsigned char digest[32];
    gwh_sha256(data,bytes,digest);
    return gwh_equal(digest,s->mpssPackSha256)?1:0;
}

int GiuliaModem::mpssSmcCall(void *cookie,struct ggs_regs *regs)
{
    (void)cookie;
#if defined(__aarch64__)
    return ggs_aarch64_call(NULL,regs);
#else
    (void)regs;
    return -1;
#endif
}

int GiuliaModem::mpssDelayMs(void *cookie,unsigned ms)
{
    (void)cookie;
    IOSleep(ms);
    return 0;
}

int GiuliaModem::mpssDelayUs(void *cookie,unsigned us)
{
    (void)cookie;
    if(us>=1000u) {
        IOSleep(us/1000u);
    } else {
        IODelay(us);
    }
    return 0;
}

int GiuliaModem::mpssMetaAlloc(void *cookie,unsigned img_idx,const void *blob,
    size_t bytes,uint64_t *pa_out)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || img_idx>=GMMP_IMAGES || !blob || !bytes || !pa_out || s->mpssMetaMem[img_idx]) {
        return -1;
    }
    size_t allocBytes=(bytes+0x3fffu) & ~(size_t)0x3fffu;
    if(!allocBytes || allocBytes>0x100000u) {
        return -1;
    }
    IOBufferMemoryDescriptor *mem=IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionInOut | kIOMemoryHostPhysicallyContiguous |
        kIOMemoryMapperNone | kIOMapWriteCombineCache,
        allocBytes,0x4000u);
    if(!mem) {
        return -1;
    }
    IOByteCount span=0u;
    uint64_t pa=(uint64_t)mem->getPhysicalSegment(0u,&span,kIOMemoryMapperNone);
    uint8_t *cpu=(uint8_t *)mem->getBytesNoCopy();
    if(!cpu || span<(IOByteCount)allocBytes || (pa & 0x3fffULL)!=0ULL ||
       pa>=GMMP_META_PA_LIMIT || allocBytes>GMMP_META_PA_LIMIT-pa) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
    /* Explicit volatile writes avoid DC ZVA on WriteCombine normal-NC memory. */
    volatile uint8_t *dst=(volatile uint8_t *)cpu;
    const uint8_t *src=(const uint8_t *)blob;
    for(size_t i=0u;i<bytes;i++) {
        dst[i]=src[i];
    }
    for(size_t i=bytes;i<allocBytes;i++) {
        dst[i]=0u;
    }
#if defined(__aarch64__)
    if(!gmmp_aarch64_cache_clean(cpu,allocBytes)) {
        OSSafeReleaseNULL(mem);
        return -1;
    }
#endif
    s->mpssMetaMem[img_idx]=mem;
    *pa_out=pa;
    return 0;
}

void GiuliaModem::mpssMetaFree(void *cookie,unsigned img_idx)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || img_idx>=GMMP_IMAGES) {
        return;
    }
    OSSafeReleaseNULL(s->mpssMetaMem[img_idx]);
}

int GiuliaModem::mpssCarveoutWrite(void *cookie,uint64_t pa,const void *src,size_t bytes)
{
    (void)cookie;
    if(!bytes || bytes>(size_t)GMMP_CARVEOUT_CHUNK_BYTES ||
       pa<GMMP_CARVEOUT_PHYS || pa-GMMP_CARVEOUT_PHYS>(uint64_t)GMMP_CARVEOUT_BYTES ||
       bytes>(uint64_t)GMMP_CARVEOUT_BYTES-(pa-GMMP_CARVEOUT_PHYS)) {
        return -1;
    }
    uint64_t mapPa=pa & ~UINT64_C(0xfff);
    size_t lead=(size_t)(pa-mapPa);
    size_t mapBytes=(lead+bytes+0xfffu) & ~(size_t)0xfffu;
    if(mapPa<GMMP_CARVEOUT_PHYS ||
       mapBytes>(uint64_t)GMMP_CARVEOUT_BYTES-(mapPa-GMMP_CARVEOUT_PHYS)) {
        return -1;
    }
    IOMemoryDescriptor *desc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)mapPa,(IOByteCount)mapBytes,kIODirectionInOut);
    IOMemoryMap *map=desc?desc->map(kIOMapWriteCombineCache):NULL;
    if(!map || map->getVirtualAddress()==0 || map->getLength()<(IOByteCount)mapBytes) {
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(desc);
        return -1;
    }
    uintptr_t baseVa=(uintptr_t)map->getVirtualAddress();
    uintptr_t dstVa=baseVa+lead;
    size_t i=0u;
    if(src) {
        const uint8_t *in=(const uint8_t *)src;
        while(i<bytes && ((dstVa+i) & 7u)!=0u) {
            *(volatile uint8_t *)(dstVa+i)=in[i];
            i++;
        }
        while(i+8u<=bytes) {
            uint64_t word=0ULL;
            memcpy(&word,in+i,sizeof(word));
            *(volatile uint64_t *)(dstVa+i)=word;
            i+=8u;
        }
        while(i<bytes) {
            *(volatile uint8_t *)(dstVa+i)=in[i];
            i++;
        }
    } else {
        while(i<bytes && ((dstVa+i) & 7u)!=0u) {
            *(volatile uint8_t *)(dstVa+i)=0u;
            i++;
        }
        while(i+8u<=bytes) {
            *(volatile uint64_t *)(dstVa+i)=0ULL;
            i+=8u;
        }
        while(i<bytes) {
            *(volatile uint8_t *)(dstVa+i)=0u;
            i++;
        }
    }
    int ok=1;
#if defined(__aarch64__)
    ok=gmmp_aarch64_cache_clean((const void *)baseVa,mapBytes);
#endif
    OSSafeReleaseNULL(map);
    OSSafeReleaseNULL(desc);
    return ok?0:-1;
}

volatile uint8_t *GiuliaModem::mpssSmemMapFn(void *cookie,uint64_t pa,size_t bytes)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || pa!=GMMP_SMEM_PHYS || bytes!=GMMP_SMEM_BYTES) {
        return NULL;
    }
    if(!s->mpssSmemDesc) {
        s->mpssSmemDesc=IOMemoryDescriptor::withPhysicalAddress(
            (IOPhysicalAddress)pa,(IOByteCount)bytes,kIODirectionInOut);
        s->mpssSmemMap=s->mpssSmemDesc?s->mpssSmemDesc->map(kIOMapWriteCombineCache):NULL;
    }
    if(!s->mpssSmemMap || s->mpssSmemMap->getVirtualAddress()==0 ||
       s->mpssSmemMap->getLength()<(IOByteCount)bytes) {
        OSSafeReleaseNULL(s->mpssSmemMap);
        OSSafeReleaseNULL(s->mpssSmemDesc);
        return NULL;
    }
    return (volatile uint8_t *)(uintptr_t)s->mpssSmemMap->getVirtualAddress();
}

void GiuliaModem::mpssSmemUnmapFn(void *cookie,volatile uint8_t *va,size_t bytes)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    (void)va;(void)bytes;
    if(!s) {
        return;
    }
    OSSafeReleaseNULL(s->mpssSmemMap);
    OSSafeReleaseNULL(s->mpssSmemDesc);
}

int GiuliaModem::mpssMmioRead32(void *cookie,uint64_t pa,uint32_t *val)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || !val || !s->ensureMpssMmioMapped()) {
        return -1;
    }
    if(pa==GMMP_MUTEX_PHYS) {
        uintptr_t base=(uintptr_t)s->mpssHwlMap->getVirtualAddress();
#if defined(__aarch64__)
        *val=gmmp_aarch64_mmio_read32(base,0u);
#else
        *val=*(const volatile uint32_t *)base;
#endif
        return 0;
    }
    if(pa>=GMMP_IPCC_MPROC_PHYS && pa<=GMMP_IPCC_MPROC_PHYS+8ULL && ((pa & 3ULL)==0ULL)) {
        uintptr_t base=(uintptr_t)s->mpssIpccMap->getVirtualAddress();
        uint32_t off=(uint32_t)(pa-GMMP_IPCC_MPROC_PHYS);
#if defined(__aarch64__)
        *val=gmmp_aarch64_mmio_read32(base,off);
#else
        *val=*(const volatile uint32_t *)(base+(uintptr_t)off);
#endif
        return 0;
    }
    return -1;
}

int GiuliaModem::mpssMmioWrite32(void *cookie,uint64_t pa,uint32_t val)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || !s->ensureMpssMmioMapped()) {
        return -1;
    }
    if(pa==GMMP_MUTEX_PHYS && (val==0u || val==1u)) {
        uintptr_t base=(uintptr_t)s->mpssHwlMap->getVirtualAddress();
#if defined(__aarch64__)
        gmmp_aarch64_mmio_write32(base,0u,val);
#else
        *(volatile uint32_t *)base=val;
#endif
        return 0;
    }
    if(pa==GMMP_IPCC_SEND_PHYS &&
       (val==GMMP_IPCC_MPSS_GLINK || val==GMMP_IPCC_MPSS_SMP2P)) {
        if(!s->claimMpssIpccBroker()) {
            return -1;
        }
        uintptr_t base=(uintptr_t)s->mpssIpccMap->getVirtualAddress();
#if defined(__aarch64__)
        gmmp_aarch64_mmio_write32(base,0x0cu,val);
#else
        *(volatile uint32_t *)(base+0x0cu)=val;
#endif
        return 0;
    }
    return -1;
}

void GiuliaModem::mpssBarrier(void *cookie)
{
    (void)cookie;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

int GiuliaModem::mpssAopLoadState(void *cookie,unsigned enable)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!s || !giulia_platform_qmp_available() || s->mpssQmpCtx.qmp_retained) {
        return -1;
    }
    uint32_t words[GMMP_QMP_CMD_WORDS];
    if(gmmp_format_qmp_load_state(enable,words)!=GMMP_OK) {
        return -1;
    }
    IOMemoryDescriptor *ramDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)QPT_MSGRAM_PA,(IOByteCount)QPT_MSGRAM_BYTES,kIODirectionInOut);
    IOMemoryMap *ramMap=ramDesc?ramDesc->map(kIOMapInhibitCache):NULL;
    IOMemoryDescriptor *ipccDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GMMP_IPCC_MPROC_PHYS,(IOByteCount)GSPP_IPCC_MPROC_BYTES,kIODirectionInOut);
    IOMemoryMap *ipccMap=ipccDesc?ipccDesc->map(kIOMapInhibitCache):NULL;
    if(!ramMap || ramMap->getVirtualAddress()==0 ||
       !ipccMap || ipccMap->getVirtualAddress()==0) {
        OSSafeReleaseNULL(ipccMap);OSSafeReleaseNULL(ipccDesc);
        OSSafeReleaseNULL(ramMap);OSSafeReleaseNULL(ramDesc);
        return -1;
    }
    bzero(&s->mpssQmpCtx,sizeof(s->mpssQmpCtx));
    s->mpssQmpCtx.ram=(uintptr_t)ramMap->getVirtualAddress();
    s->mpssQmpCtx.ipcc=(uintptr_t)ipccMap->getVirtualAddress();
    s->mpssQmpCtx.epoch=s->mpssQmpEpoch++;
    const struct qpt_io qio={
        &s->mpssQmpCtx,QPT_MSGRAM_BYTES,
        gmmp_k_qmp_read32,gmmp_k_qmp_write32,gmmp_k_qmp_barrier,
        gmmp_k_qmp_kick,gmmp_k_qmp_now_us,gmmp_k_qmp_delay_us,
        gmmp_k_qmp_claim,gmmp_k_qmp_owns,gmmp_k_qmp_release
    };
    struct qpt_state qst={};
    int rc=qpt_open(&qio,&qst);
    if(rc==QPT_OK) {
        rc=qpt_send(&qio,&qst,words,GMMP_QMP_CMD_BYTES);
    }
    int crc=qpt_close(&qio,&qst);
    if(crc!=QPT_OK && qst.leased) {
        s->mpssQmpCtx.qmp_retained=1u;
    }
    OSSafeReleaseNULL(ipccMap);OSSafeReleaseNULL(ipccDesc);
    OSSafeReleaseNULL(ramMap);OSSafeReleaseNULL(ramDesc);
    return (rc==QPT_OK && crc==QPT_OK)?0:-1;
}

void GiuliaModem::mpssCheckpoint(void *cookie,const char *step,uint32_t a,uint32_t b_val)
{
    (void)cookie;
    IOLog("GIULIA MODEM MPSS: step=%s a=0x%x b=0x%x lun5_ro=1 phys_lun5_writes=0\n",
          step?step:"?",(unsigned)a,(unsigned)b_val);
    IOSleep(15);
}

struct gmmp_ops GiuliaModem::mpssOps()
{
    struct gmmp_ops ops={};
    ops.cookie=this;
    ops.verify_pack=mpssVerifyPack;
    ops.smc_call=mpssSmcCall;
    ops.delay_ms=mpssDelayMs;
    ops.delay_us=mpssDelayUs;
    ops.meta_alloc=mpssMetaAlloc;
    ops.meta_free=mpssMetaFree;
    ops.carveout_write=mpssCarveoutWrite;
    ops.smem_map=mpssSmemMapFn;
    ops.smem_unmap=mpssSmemUnmapFn;
    ops.mmio_read32=mpssMmioRead32;
    ops.mmio_write32=mpssMmioWrite32;
    ops.barrier=mpssBarrier;
    ops.aop_load_state=mpssAopLoadState;
    ops.checkpoint=mpssCheckpoint;
    return ops;
}
#endif /* KERNEL */

void GiuliaModem::reportMpssStatus()
{
    int debug=0,mpssOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_modem_mpss",&mpssOpt,sizeof(mpssOpt));
    struct gmmp_memmap mm={};
#if defined(KERNEL)
    fillMpssMemmap(&mm);
    IOMemoryDescriptor *smemDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GMMP_SMEM_PHYS,(IOByteCount)GMMP_SMEM_BYTES,kIODirectionIn);
    IOMemoryMap *smemMap=smemDesc?smemDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;
    IOMemoryDescriptor *ipccDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GMMP_IPCC_MPROC_PHYS,(IOByteCount)GSPP_IPCC_MPROC_BYTES,kIODirectionIn);
    IOMemoryMap *ipccMap=ipccDesc?ipccDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;
    IOMemoryDescriptor *hwlDesc=IOMemoryDescriptor::withPhysicalAddress(
        (IOPhysicalAddress)GMMP_MUTEX_PHYS,(IOByteCount)0x1000u,kIODirectionIn);
    IOMemoryMap *hwlMap=hwlDesc?hwlDesc->map(kIOMapReadOnly|kIOMapInhibitCache):NULL;

    struct gmmp_k_ro_smem_ctx smemCtx={
        smemMap?(uintptr_t)smemMap->getVirtualAddress():0u,
        smemMap?(uint32_t)GMMP_SMEM_BYTES:0u
    };
    struct gmmp_k_ro_ipcc_ctx ipccCtx={
        ipccMap?(uintptr_t)ipccMap->getVirtualAddress():0u,
        hwlMap?(uintptr_t)hwlMap->getVirtualAddress():0u
    };
    const struct gspp_smem_ro_io smemRo={&smemCtx,gmmp_k_ro_smem_read,gmmp_k_ro_barrier};
    const struct gspp_ipcc_ro_io ipccRo={&ipccCtx,gmmp_k_ro_ipcc_read32,
                                         hwlMap?gmmp_k_ro_hwl_read32:NULL};
    (void)gmmp_status_ro(&mm,mpssPack,mpssPackBytes,mpssPackVerified?1u:0u,
                         (debug==1)?1u:0u,(mpssOpt==1)?1u:0u,(uint32_t)mode,
                         smemMap?&smemRo:NULL,ipccMap?&ipccRo:NULL,&b->mpss_ro);
    OSSafeReleaseNULL(hwlMap);OSSafeReleaseNULL(hwlDesc);
    OSSafeReleaseNULL(ipccMap);OSSafeReleaseNULL(ipccDesc);
    OSSafeReleaseNULL(smemMap);OSSafeReleaseNULL(smemDesc);
#else
    (void)gmmp_status_ro(&mm,mpssPack,mpssPackBytes,mpssPackVerified?1u:0u,
                         (debug==1)?1u:0u,(mpssOpt==1)?1u:0u,(uint32_t)mode,
                         NULL,NULL,&b->mpss_ro);
#endif
    char line[384];
    if(giulia_modem_mpss_format_status(&b->mpss_pas,&b->mpss_ro,line,sizeof(line))>0u) {
        IOLog("%s\n",line);
    }
    if(giulia_modem_mpss_format_detail(&b->mpss_pas,&b->mpss_ro,line,sizeof(line))>0u) {
        IOLog("%s\n",line);
    }
}

void GiuliaModem::runMpssStart()
{
    int debug=0,mpssOpt=0;
    PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    PE_parse_boot_argn("giulia_modem_mpss",&mpssOpt,sizeof(mpssOpt));
    if(debug!=1 || mpssOpt!=1 || !mpssPackVerified || !mpssPack || !mpssPackBytes) {
        IOLog("GIULIA MODEM MPSS: start refused gate(debug=%d,opt_in=%d,fw_ok=%u) lun5_ro=1 phys_lun5_writes=0 writes=0\n",
              debug,mpssOpt,(unsigned)mpssPackVerified);
        return;
    }
#if defined(KERNEL)
    struct gmmp_config cfg;
    gmmp_default_config(&cfg);
    cfg.debug_enabled=1u;
    cfg.mpss_opt_in=1u;
    cfg.lun5_ro_confirmed=1u;
    struct gmmp_memmap mm={};
    fillMpssMemmap(&mm);
    struct gmmp_ops ops=mpssOps();
    int rc=gmmp_start(&ops,&cfg,&mm,&b->lun5_store,mpssPack,mpssPackBytes,&b->mpss_pas);
    if(rc!=GMMP_OK && !b->mpss_pas.quarantined) {
        releaseMpssIpccBroker();
        releaseMpssMmio();
    }
    IOLog("GIULIA MODEM MPSS: start finished rc=%d stage=%s pas38=%u pas4=%u smp2p=%u rx=%u rb=%u quar=%u lun5_ro=1 phys_lun5_writes=%llu writes=%llu\n",
          rc,gmmp_stage_name(b->mpss_pas.stage),
          (unsigned)b->mpss_pas.pas38_auth,(unsigned)b->mpss_pas.pas4_auth,
          (unsigned)b->mpss_pas.smp2p_ready,(unsigned)b->mpss_pas.glink_rx_present,
          (unsigned)b->mpss_pas.rollback_ok,(unsigned)b->mpss_pas.quarantined,
          (unsigned long long)b->mpss_pas.physical_lun5_writes,
          (unsigned long long)b->mpss_pas.hw_writes);
#else
    IOLog("GIULIA MODEM MPSS: start unsupported-on-host-build lun5_ro=1 phys_lun5_writes=0 writes=0\n");
#endif
    reportMpssStatus();
}

void GiuliaModem::runMpssStop()
{
#if defined(KERNEL)
    if(!b->mpss_pas.running && b->mpss_pas.auth_mask==0u) {
        IOLog("GIULIA MODEM MPSS: stop skipped stage=%s lun5_ro=1 phys_lun5_writes=0\n",
              gmmp_stage_name(b->mpss_pas.stage));
        return;
    }
    struct gmmp_config cfg;
    gmmp_default_config(&cfg);
    struct gmmp_ops ops=mpssOps();
    int rc=gmmp_stop(&ops,&cfg,&b->mpss_pas);
    if(rc==GMMP_OK && !b->mpss_pas.quarantined) {
        releaseMpssIpccBroker();
        releaseMpssMmio();
    }
    IOLog("GIULIA MODEM MPSS: stop finished rc=%d stage=%s stop_ack=%u quar=%u lun5_ro=1 phys_lun5_writes=%llu\n",
          rc,gmmp_stage_name(b->mpss_pas.stage),(unsigned)b->mpss_pas.smp2p_stop_ack,
          (unsigned)b->mpss_pas.quarantined,(unsigned long long)b->mpss_pas.physical_lun5_writes);
#else
    IOLog("GIULIA MODEM MPSS: stop unsupported-on-host-build lun5_ro=1 phys_lun5_writes=0\n");
#endif
    reportMpssStatus();
}

int GiuliaModem::enqueueAction(void *cookie,const struct gmr_action *action)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!__atomic_load_n(&modemPlatform,__ATOMIC_ACQUIRE))return GMR_UNSUPPORTED;
    /* Cancellation/removal retires core operations before the worker reaches
     * their local queue entries. Reclaim those slots now so a full TX queue
     * cannot prevent the DATA_REMOVE that must drain submitted DMA. */
    unsigned keep=0;
    for(unsigned i=0;i<s->b->action_count;i++) {
        const struct gmr_action queued=s->b->actions[(s->b->action_head+i)%GMR_PENDING];
        bool live=false;
        for(unsigned j=0;j<GMR_PENDING;j++)if(s->b->runtime.pending[j].used &&
            s->b->runtime.pending[j].action.kind==queued.kind &&
            gmr_identity_equal(&s->b->runtime.pending[j].action.id,&queued.id)) {live=true;break;}
        if(live)s->b->actions[(s->b->action_head+keep++)%GMR_PENDING]=queued;
    }
    s->b->action_count=keep;
    if(s->b->action_count>=GMR_PENDING)return GMR_FULL;
    unsigned at=(s->b->action_head+s->b->action_count)%GMR_PENDING;
    s->b->actions[at]=*action;s->b->action_count++;return GMR_OK;
}

int GiuliaModem::enqueuePacket(void *cookie,const struct gmr_identity *id,const uint8_t *data,size_t bytes)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    if(!id || !data || !bytes || bytes>GMR_PAYLOAD)return GMR_ARGUMENT;
    if(s->b->packet_count==16)return GMR_FULL;
    struct gm_packet *packet=&s->b->packets[(s->b->packet_head+s->b->packet_count)%16];
    packet->id=*id;packet->bytes=bytes;memcpy(packet->payload,data,bytes);
    s->b->packet_count++;return GMR_OK;
}

int GiuliaModem::submit(const struct gmr_command *command)
{
    if(!command || command->bytes>GMR_PAYLOAD)return GMR_ARGUMENT;
    IOLockLock(lock);
    int result=GMR_OK;
    if(closing || !mode || !workerRunning)result=GMR_STATE;
    else if(b->command_count==16)result=GMR_FULL;
    else {
        b->commands[(b->command_head+b->command_count)%16]=*command;
        b->command_count++;
    }
    IOLockUnlock(lock);return result;
}

int GiuliaModem::snapshot(struct gmr_snapshot *snapshot)
{
    if(!snapshot)return GMR_ARGUMENT;
    IOLockLock(lock);gmr_snapshot(&b->runtime,snapshot);IOLockUnlock(lock);return GMR_OK;
}

void GiuliaModem::reportLocked()
{
    gmr_snapshot(&b->runtime,&b->snapshot);
    const struct gmr_snapshot *s=&b->snapshot;
    unsigned up=0;
    for(unsigned i=0;i<GMR_BEARERS;i++)if(s->bearers[i].state==GMR_BEARER_UP)up++;
    IOLog("GIULIA MODEM: epoch=%llu lifecycle=%u last_error=%u pending=%u stale=%llu provider=%u mode=%d resources=%u storage_dirty=%u durable=%u bearers_up=%u\n",
          s->epoch,s->lifecycle,s->last_error,s->pending_count,s->stale_events,
          __atomic_load_n(&modemPlatform,__ATOMIC_ACQUIRE)!=NULL,mode,
          s->resources_owned,s->storage_dirty,s->storage_durable,up);
    IOLog("GIULIA MODEM: last_fault=%u fault_epoch=%llu fault_count=%llu\n",
          s->last_fault,s->fault_epoch,s->fault_count);
    for(unsigned i=0;i<GMR_SLOTS;i++)
        IOLog("GIULIA MODEM: epoch=%llu slot=%u generation=%u sim=%u registration=%u ims=%u call=%u sms=%u\n",
              s->epoch,i,s->slots[i].generation,s->slots[i].sim,s->slots[i].registration,
              s->slots[i].ims,s->slots[i].call,s->slots[i].sms);
}

int GiuliaModem::terminal(const char *command)
{
    if(!strcmp(command,"modem.status")) {
        IOLockLock(lock);reportLocked();IOLockUnlock(lock);return 1;
    }
    if(!strcmp(command,"modem.mpss.status")) {
        IOLockLock(lock);
        if(mpssOpActive) {
            IOLog("GIULIA MODEM MPSS: command=modem.mpss.status busy=1 stage=%s lun5_ro=1 phys_lun5_writes=0 writes=0\n",
                  gmmp_stage_name(b->mpss_pas.stage));
            IOLockUnlock(lock);
            return 1;
        }
        mpssOpActive=true;
        IOLockUnlock(lock);
        reportMpssStatus();
        IOLockLock(lock);
        mpssOpActive=false;
        IOLockUnlock(lock);
        return 1;
    }
    bool mpssStart=!strcmp(command,"modem.mpss.start");
    bool mpssStop=!strcmp(command,"modem.mpss.stop");
    if(mpssStart || mpssStop) {
        int debug=0,mpssOpt=0;
        PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
        PE_parse_boot_argn("giulia_modem_mpss",&mpssOpt,sizeof(mpssOpt));
        IOLockLock(lock);
        if(debug!=1 || mpssOpt!=1 || closing || !workerRunning ||
           (mpssStart && !mpssPackVerified)) {
            IOLog("GIULIA MODEM MPSS: command=%s rejected=requires-giulia_debug-1-giulia_modem_mpss-1-and-verified-GMFWPK1 debug=%d opt_in=%d fw_ok=%u lun5_ro=1 phys_lun5_writes=0 writes=0\n",
                  command,debug,mpssOpt,(unsigned)mpssPackVerified);
        } else if(b->mpss_request!=0u || mpssOpActive) {
            IOLog("GIULIA MODEM MPSS: command=%s busy=1 lun5_ro=1 phys_lun5_writes=0 writes=0\n",command);
        } else {
            b->mpss_request=mpssStart?1u:2u;
            IOLog("GIULIA MODEM MPSS: command=%s queued=1 completion=asynchronous lun5_ro=1 phys_lun5_writes=0\n",command);
        }
        IOLockUnlock(lock);
        return 1;
    }
    unsigned kind=!strcmp(command,"modem.stop")?GMR_CMD_STOP:
        !strcmp(command,"modem.suspend")?GMR_CMD_SUSPEND:
        !strcmp(command,"modem.resume")?GMR_CMD_RESUME:0;
    bool start=!strcmp(command,"modem.start");
    if(!kind && !start)return 0;
    int debug=0;PE_parse_boot_argn("giulia_debug",&debug,sizeof(debug));
    IOLockLock(lock);
    int result=GMR_STATE;
    if(debug==1 && mode && !closing && workerRunning) {
        if(start) {
            result=b->start_requested?GMR_BUSY:GMR_OK;
            if(!result)b->start_requested=1;
        } else if(b->command_count<16) {
            struct gmr_command *c=&b->commands[(b->command_head+b->command_count)%16];
            bzero(c,sizeof(*c));c->kind=kind;c->slot=GMR_NO_SLOT;c->bearer=GMR_NO_BEARER;
            b->command_count++;result=GMR_OK;
        } else result=GMR_FULL;
    }
    IOLog("GIULIA MODEM: command=%s queue_result=%d completion=asynchronous\n",command,result);
    IOLockUnlock(lock);return 1;
}

void GiuliaModem::tickLocked()
{
    uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
    (void)gmr_tick(&b->runtime,ns/1000000);
}

void GiuliaModem::executeLocked()
{
    tickLocked();
    if(!closing && mode==2 && !autoAttempted && __atomic_load_n(&modemPlatform,__ATOMIC_ACQUIRE)) {
        autoAttempted=true;b->start_requested=1;
    }
    if(b->start_requested) {
        b->start_requested=0;int result=gmr_start(&b->runtime);
        IOLog("GIULIA MODEM: start submitted result=%d\n",result);
    }
    if(b->command_count) {
        int result=gmr_submit(&b->runtime,&b->commands[b->command_head]);
        b->command_head=(b->command_head+1)%16;b->command_count--;
        IOLog("GIULIA MODEM: operation submitted result=%d\n",result);
    }
}

void GiuliaModem::worker(void *cookie,wait_result_t)
{
    GiuliaModem *s=(GiuliaModem *)cookie;
    for(;;) {
        IOLockLock(s->lock);s->executeLocked();
        unsigned mpssReq=0u;
        if(s->b->mpss_request!=0u && !s->mpssOpActive) {
            mpssReq=s->b->mpss_request;
            s->b->mpss_request=0u;
            s->mpssOpActive=true;
        }
        bool mpssDone=(mpssReq==0u && !s->mpssOpActive &&
                       (!s->b->mpss_pas.running || s->b->mpss_pas.quarantined));
        bool finished=s->closing && mpssDone &&
            (s->b->runtime.state.lifecycle==GMR_OFF ||
             s->b->runtime.state.lifecycle==GMR_ISOLATED);
        if(finished) {
            if(s->b->runtime.state.lifecycle==GMR_ISOLATED || s->b->mpss_pas.quarantined) {
                s->pinned=true;
            }
            s->workerRunning=false;IOLockWakeup(s->lock,&s->workerRunning,false);
            IOLockUnlock(s->lock);break;
        }
        if(mpssReq!=0u) {
            IOLockUnlock(s->lock);
            if(mpssReq==1u) {
                s->runMpssStart();
            } else {
                s->runMpssStop();
            }
            IOLockLock(s->lock);
            s->mpssOpActive=false;
            IOLockUnlock(s->lock);
            continue;
        }
        bool have=false;
        while(s->b->action_count && !have) {
            s->b->action=s->b->actions[s->b->action_head];
            s->b->action_head=(s->b->action_head+1)%GMR_PENDING;s->b->action_count--;
            for(unsigned i=0;i<GMR_PENDING;i++) {
                const struct gmr_pending *pending=&s->b->runtime.pending[i];
                if(pending->used && pending->action.kind==s->b->action.kind &&
                   gmr_identity_equal(&pending->action.id,&s->b->action.id)) {have=true;break;}
            }
        }
        bool havePacket=false;
        while(s->b->packet_count && !havePacket) {
            s->b->packet=s->b->packets[s->b->packet_head];
            s->b->packet_head=(s->b->packet_head+1)%16;s->b->packet_count--;
            const struct gmr_identity *id=&s->b->packet.id;
            if(id->epoch==s->b->runtime.state.epoch && id->bearer<GMR_BEARERS && id->slot<GMR_SLOTS) {
                const struct gmr_bearer *bearer=&s->b->runtime.state.bearers[id->bearer];
                havePacket=bearer->state==GMR_BEARER_UP && bearer->slot==id->slot &&
                    bearer->slot_generation==id->slot_generation && bearer->endpoint_generation==id->endpoint_generation &&
                    bearer->generation==id->bearer_generation;
                if(havePacket) {
                    havePacket=false;
                    for(unsigned i=0;i<GMR_EVENTS;i++)if(s->b->runtime.rx_pending[i].used &&
                        gmr_identity_equal(&s->b->runtime.rx_pending[i].id,id)) {havePacket=true;break;}
                }
            }
        }
        IOLockUnlock(s->lock);
        const struct gmp_platform *p=__atomic_load_n(&modemPlatform,__ATOMIC_ACQUIRE);
        if(have) {
            int result=p?p->submit(p->ctx,&s->b->action):GMR_UNSUPPORTED;
            if(result) {
                bzero(&s->b->event,sizeof(s->b->event));
                s->b->event.kind=s->b->action.kind==GMR_ACT_QMI?GMR_EV_QMI_RESPONSE:GMR_EV_COMPLETE;
                s->b->event.action_kind=s->b->action.kind;
                s->b->event.id=s->b->action.id;s->b->event.status=result;
                IOLockLock(s->lock);s->tickLocked();(void)gmr_event(&s->b->runtime,&s->b->event);IOLockUnlock(s->lock);
            }
        }
        if(havePacket) {
            int result=p?p->deliver_packet(p->ctx,&s->b->packet.id,s->b->packet.payload,s->b->packet.bytes):GMR_UNSUPPORTED;
            bzero(&s->b->event,sizeof(s->b->event));
            s->b->event.kind=result?GMR_EV_DATA_ERROR:GMR_EV_DATA_DELIVERED;
            s->b->event.id=s->b->packet.id;s->b->event.status=result?GMR_IO:GMR_OK;
            s->b->event.value=(uint32_t)s->b->packet.bytes;
            IOLockLock(s->lock);s->tickLocked();(void)gmr_event(&s->b->runtime,&s->b->event);IOLockUnlock(s->lock);
        }
        for(unsigned i=0;p && i<16;i++) {
            bzero(&s->b->event,sizeof(s->b->event));
            int result=p->poll(p->ctx,&s->b->event);
            if(!result)break;
            IOLockLock(s->lock);
            s->tickLocked();
            if(result<0) {
                s->b->event.kind=GMR_EV_FATAL;s->b->event.id.epoch=s->b->runtime.state.epoch;
                s->b->event.status=GMR_IO;
            }
            (void)gmr_event(&s->b->runtime,&s->b->event);
            IOLockUnlock(s->lock);
            if(result<0)break;
        }
        IOSleep(10);
    }
    s->release();thread_terminate(current_thread());
}

bool GiuliaModem::start(IOService *provider)
{
    if(!IOService::start(provider))return false;
    unsigned expected=0;
    if(!__atomic_compare_exchange_n(&modemOwner,&expected,1u,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return false;
    ownsTerminal=true;PE_parse_boot_argn("giulia_modem",&mode,sizeof(mode));
    if(mode<0 || mode>2)mode=0;
    IOLog("GIULIA MODEM: runtime ABI=1; single lifecycle/subscription/bearer/storage owner\n");
    IOLog("%s\n",GIULIA_MODEM_BUILD_MARKER);
    IOLog("%s\n",giulia_platform_resources_identity());
    thread_t thread;workerRunning=true;retain();
    if(kernel_thread_start(worker,this,&thread)!=KERN_SUCCESS) {
        workerRunning=false;release();return false;
    }
    thread_deallocate(thread);
    /* A published kernel entrypoint may race stop(). Keep its lock and core
     * address valid until reboot, even after the worker is quiescent. */
    retain();
    __atomic_store_n(&modemService,this,__ATOMIC_RELEASE);
    __atomic_store_n(&modemOnline,1u,__ATOMIC_RELEASE);
    registerService();return true;
}

void GiuliaModem::stop(IOService *provider)
{
    if(ownsTerminal)__atomic_store_n(&modemOnline,0u,__ATOMIC_RELEASE);
    IOLockLock(lock);closing=true;b->start_requested=0;b->command_count=0;
    if(b->mpss_pas.running || b->mpss_pas.auth_mask!=0u) {
        b->mpss_request=2u;
    } else {
        b->mpss_request=0u;
    }
    if(b->runtime.state.lifecycle!=GMR_OFF && b->runtime.state.lifecycle!=GMR_ISOLATED) {
        struct gmr_command *c=&b->commands[0];bzero(c,sizeof(*c));
        c->kind=GMR_CMD_STOP;c->slot=GMR_NO_SLOT;c->bearer=GMR_NO_BEARER;
        b->command_head=0;b->command_count=1;
    }
    while(workerRunning)IOLockSleep(lock,&workerRunning,THREAD_UNINT);
    IOLockUnlock(lock);
    if(pinned)IOLog("GIULIA MODEM: unresolved ownership retained; service pinned\n");
    IOService::stop(provider);
}

void GiuliaModem::free()
{
#if defined(KERNEL)
    if(!b || !b->mpss_pas.quarantined) {
        releaseMpssIpccBroker();
        releaseMpssMmio();
        OSSafeReleaseNULL(mpssSmemMap);
        OSSafeReleaseNULL(mpssSmemDesc);
        for(unsigned i=0u;i<GMMP_IMAGES;i++) {
            OSSafeReleaseNULL(mpssMetaMem[i]);
        }
    }
#endif
    if(b)IOFree(b,sizeof(*b));
    if(lock)IOLockFree(lock);
    IOService::free();
}

extern "C" int giulia_modem_submit(const struct gmr_command *c)
{
    GiuliaModem *s=__atomic_load_n(&modemService,__ATOMIC_ACQUIRE);
    return s && __atomic_load_n(&modemOnline,__ATOMIC_ACQUIRE)?s->submit(c):GMR_STATE;
}
extern "C" int giulia_modem_get_snapshot(struct gmr_snapshot *snapshot)
{
    GiuliaModem *s=__atomic_load_n(&modemService,__ATOMIC_ACQUIRE);
    return s && __atomic_load_n(&modemOnline,__ATOMIC_ACQUIRE)?s->snapshot(snapshot):GMR_STATE;
}
extern "C" int giulia_modem_mpss_register_pack(const void *pack,size_t bytes,
    uint64_t phys,const uint8_t expected_sha256[32])
{
    GiuliaModem *s=__atomic_load_n(&modemService,__ATOMIC_ACQUIRE);
    return s && __atomic_load_n(&modemOnline,__ATOMIC_ACQUIRE)
        ? s->registerMpssPack(pack,bytes,phys,expected_sha256)
        : GMMP_E_STATE;
}
extern "C" int giulia_modem_terminal(const char *command)
{
    if(!command || strncmp(command,"modem.",6))return 0;
    GiuliaModem *s=__atomic_load_n(&modemService,__ATOMIC_ACQUIRE);
    if(!s || !__atomic_load_n(&modemOnline,__ATOMIC_ACQUIRE)) {
        IOLog("GIULIA MODEM: offline command=%s\n",command);return 1;
    }
    return s->terminal(command);
}
#endif
