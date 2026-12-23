/* Host-only IOKit boundary fixture; production methods are generated beside it
 * by ios16_wifi_runtime.py. Run through that driver, not standalone. */
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>
#include <vector>
#include "giulia_wifi_pci.h"
#include "giulia_wifi_link.h"
#include "giulia_wifi_smmu.h"
#include "giulia_wifi_mhi.h"
#include "giulia_wifi_ce.h"
#include "giulia_wifi_apple.h"
#include "giulia_wifi_firmware.h"
#include "giulia_platform_qmp.h"
#include "giulia_wifi_pmu.h"
#include "giulia_wifi_mapping.h"
#include "giulia_wifi_network.h"
#include "giulia_wifi_dp.h"
#include "giulia_wifi_station.h"
#include "giulia_wifi_rsn.h"
#include "giulia_wifi_security.h"
#include "ios16_wifi_crypto_host.inc"
#define GW_ARENA_BYTES GWMAP_ARENA_BYTES
#define GW_IOVA GWMAP_IOVA
#define GW_CE_OFFSET GWMAP_CE_OFFSET
#define GW_ALLOC_START GWMAP_ALLOC_START

using vm_offset_t = uintptr_t;
using IOByteCount = size_t;
using UInt32 = uint32_t;
using IOReturn = uint32_t;
using task_t = void *;
using ifnet_t = void *;
using IOOptionBits = unsigned;
using errno_t = int;
static unsigned long gPhysBase=0x880000000ULL,gPhysSize=0x100000000ULL;
static void *kernel_task=nullptr;
enum {kIODirectionIn=1,kIODirectionOut=2,kIODirectionInOut=3,kIOMemoryHostPhysicallyContiguous=0x80,
    kIOMemoryMapperNone=0x800,kIOMapInhibitCache=0x200};
enum : IOReturn {
    kIOReturnSuccess=0, kIOReturnBadArgument=0xe00002c2,
    kIOReturnNoMemory=0xe00002bd, kIOReturnNotReady=0xe00002d8,
    kIOReturnBusy=0xe00002d5, kIOReturnUnsupported=0xe00002c7,
    kIOReturnNoSpace=0xe00002db,kIOReturnError=0xe00002bc,
};
static std::map<void *,size_t> allocations;
static unsigned allocationCalls, failAllocation;
static void *IOMallocData(size_t n) {
    if (++allocationCalls==failAllocation) return nullptr;
    void *p=malloc(n); assert(p); allocations[p]=n; return p;
}
static void *IOMallocZeroData(size_t n) {
    void *p=IOMallocData(n); if(p) memset(p,0,n); return p;
}
static void IOFreeData(void *p,size_t n) {
    assert(allocations.count(p) && allocations[p]==n);
    allocations.erase(p);free(p);
}
static void IOFree(void *p,size_t n) {IOFreeData(p,n);}
struct IOLock { std::mutex mutex;bool locked=false;unsigned entries=0; };
static unsigned locks;
static bool failLock;
static std::atomic<unsigned> lockWaits{0};
static IOLock *IOLockAlloc() {if(failLock)return nullptr;++locks;return new IOLock;}
static void IOLockLock(IOLock *l) {
    assert(l);if(!l->mutex.try_lock()){++lockWaits;l->mutex.lock();}
    assert(!l->locked);l->locked=true;++l->entries;
}
static bool IOLockTryLock(IOLock *l) {
    assert(l);if(!l->mutex.try_lock())return false;
    assert(!l->locked);l->locked=true;++l->entries;return true;
}
static void IOLockUnlock(IOLock *l) { assert(l && l->locked);l->locked=false;l->mutex.unlock(); }
static void IOLockFree(IOLock *l) {assert(!l->locked && locks);--locks;delete l;}
static uint64_t runtimeNow=1000;
static uint64_t gw_now(void *) {return runtimeNow;}
static void IOLog(const char *,...) {}
struct OSObject { virtual ~OSObject()=default; };
struct IOService : OSObject {
    IOService *provider=nullptr;
    unsigned releaseCalls=0;
    IOService *getProvider() { return provider; }
    void release() {++releaseCalls;}
};
struct IONetworkController : IOService {
    unsigned stopCalls=0;
    void free() {}
    void stop(IOService *) {++stopCalls;}
};
static unsigned serviceTerminations,serviceDetaches,serviceReleases;
struct IO80211Interface : IOService {
    bool terminated=false,detached=false;
    void terminate() {assert(!terminated);terminated=true;++serviceTerminations;}
    void detach(IOService *) {assert(terminated && !detached);detached=true;++serviceDetaches;}
    void release() {assert(terminated && detached);++serviceReleases;delete this;}
};
struct FakeIfnet {void *softc;unsigned detachCalls=0,releaseCalls=0;};
static int ifnet_detach(ifnet_t p) {++((FakeIfnet *)p)->detachCalls;return 0;}
static void *ifnet_softc(ifnet_t p) {return ((FakeIfnet *)p)->softc;}
static void ifnet_release(ifnet_t p) {++((FakeIfnet *)p)->releaseCalls;}
static void IOSleep(unsigned);
struct IOMemoryDescriptor;
static unsigned descriptors,maps,descriptorCalls,mapCalls,failDescriptor,failMap;
static unsigned badMapping; // 1: short length, 2: NULL VA, 3: overflowing VA.
static std::vector<std::pair<char,uint64_t>> releases;
struct IOMemoryMap {
    IOMemoryDescriptor *owner;
    uintptr_t address;
    size_t length;
    uintptr_t getVirtualAddress() {return address;}
    size_t getLength() {return length;}
    void release();
};
struct IOMemoryDescriptor {
    std::vector<uint8_t> bytes;
    bool shortRead=false,shortWrite=false,failPrepare=false;
    uint64_t physical=0;
    unsigned activeMaps=0,wireCount=0,prepareCalls=0,completeCalls=0,lastPrepareDir=0,lastCompleteDir=0;
    std::atomic<bool> *writeEntered=nullptr,*allowWrite=nullptr;
    explicit IOMemoryDescriptor(size_t n=0):bytes(n) {}
    virtual ~IOMemoryDescriptor(){assert(!wireCount);}
    static IOMemoryDescriptor *withPhysicalAddress(uint64_t pa,size_t n,unsigned options) {
        assert(options==kIODirectionInOut && pa && n);
        if(++descriptorCalls==failDescriptor)return nullptr;
        auto *p=new IOMemoryDescriptor(n);p->physical=pa;++descriptors;return p;
    }
    IOMemoryMap *map(unsigned options) {
        assert(options==kIOMapInhibitCache);
        if(++mapCalls==failMap)return nullptr;
        uintptr_t address=badMapping==2?0:badMapping==3?UINTPTR_MAX-3:(uintptr_t)bytes.data();
        auto *p=new IOMemoryMap{this,address,bytes.size()-(badMapping==1)};
        ++maps;++activeMaps;return p;
    }
    virtual void release() {
        assert(!activeMaps && !wireCount && descriptors);--descriptors;releases.emplace_back('d',physical);delete this;
    }
    IOReturn prepare(unsigned direction=0) {
        ++prepareCalls;lastPrepareDir=direction;
        if(failPrepare)return kIOReturnError;
        ++wireCount;return kIOReturnSuccess;
    }
    IOReturn complete(unsigned direction=0) {
        assert(wireCount);--wireCount;++completeCalls;lastCompleteDir=direction;return kIOReturnSuccess;
    }
    size_t getLength() { return bytes.size(); }
    size_t readBytes(size_t offset,void *p,size_t n) {
        /* Mirror XNU IOGeneralMemoryDescriptor::dmaCommandOperation: unwired read panics. */
        assert(wireCount && offset<=bytes.size() && n<=bytes.size()-offset);
        size_t used=shortRead&&n?n-1:n;memcpy(p,bytes.data()+offset,used);return used;
    }
    size_t writeBytes(size_t offset,const void *p,size_t n) {
        /* Mirror XNU IOGeneralMemoryDescriptor::dmaCommandOperation: unwired write panics. */
        assert(wireCount && offset<=bytes.size() && n<=bytes.size()-offset);
        if(writeEntered) {
            writeEntered->store(true);
            while(!allowWrite->load())std::this_thread::yield();
        }
        size_t used=shortWrite&&n?n-1:n;memcpy(bytes.data()+offset,p,used);return used;
    }
};
void IOMemoryMap::release() {
    assert(maps && owner->activeMaps);--maps;--owner->activeMaps;
    releases.emplace_back('m',owner->physical);delete this;
}
static unsigned bufferCalls,failBuffer,buffers;
static unsigned badBuffer; // 1: short segment, 2: unaligned, 3: outside RAM, 4: overlapping tables.
struct IOBufferMemoryDescriptor : IOMemoryDescriptor {
    void *storage=nullptr;
    size_t length=0;
    static IOBufferMemoryDescriptor *inTaskWithOptions(void *,unsigned options,size_t n,size_t alignment) {
        assert(options==(kIODirectionInOut|kIOMemoryHostPhysicallyContiguous|kIOMemoryMapperNone|kIOMapInhibitCache));
        assert((n==GW_ARENA_BYTES && alignment==0x200000) || (n==0x4000 && alignment==0x4000));
        if(++bufferCalls==failBuffer)return nullptr;
        auto *p=new IOBufferMemoryDescriptor;
        assert(!posix_memalign(&p->storage,alignment,n));p->length=n;
        p->physical=gPhysBase+(n==GW_ARENA_BYTES?0x200000:badBuffer==4?0x200000:0x10000000);
        if(badBuffer==2)p->physical+=1;if(badBuffer==3)p->physical+=gPhysSize;
        ++buffers;return p;
    }
    uint64_t getPhysicalSegment(size_t offset,IOByteCount *n,unsigned options) {
        assert(offset==0 && options==kIOMemoryMapperNone);*n=length-(badBuffer==1);return physical;
    }
    void *getBytesNoCopy() {return storage;}
    void release() override {assert(buffers);--buffers;free(storage);delete this;}
};
struct IOExternalMethodDispatch {};
struct IOExternalMethodArguments {
    uint32_t scalarInputCount=0,scalarOutputCount=0;
    size_t structureInputSize=0,structureOutputSize=0;
    const void *structureInput=nullptr;
    void *structureOutput=nullptr;
    IOMemoryDescriptor *structureInputDescriptor=nullptr,*structureOutputDescriptor=nullptr;
    uint32_t structureOutputDescriptorSize=0;
};
struct IOUserClient : IOService {
    bool terminated=false;
    bool initWithTask(task_t,void *,UInt32) { return true; }
    void terminate() { terminated=true; }
    void free() {}
};
#define OSDeclareDefaultStructors(type)
#define OSDefineMetaClassAndStructors(type,base)
#define OSDynamicCast(type,value) dynamic_cast<type *>(value)
#define APPLE_KEXT_OVERRIDE
#define OSSafeReleaseNULL(p) do {if(p){(p)->release();(p)=nullptr;}} while(0)
class IO80211Controller;
#include "wifi_runtime_types.inc"
class IO80211Controller : public IONetworkController {
public:
    giulia_wifi_runtime *r=nullptr;
    IOReturn query(const gwi_request &,void *,size_t *,gwi_cursor *);
    void free();
    void stop(IOService *);
};
// QMP handshake behavior is separately tested in ios16_wifi_qmp.c. Preserve
// its caller-provided uncertain/retained flag while testing teardown here.
static void gw_qmp_stop(giulia_wifi_runtime *) {}
#include "ios16_wifi_network_stubs.inc"
#include "wifi_network_under_test.inc"
#include "wifi_mapping_under_test.inc"
#include "wifi_runtime_under_test.inc"
static giulia_wifi_runtime *finishingWorker;
static unsigned sleepCalls,tryLockSleeps,traceSleeps;
static void IOSleep(unsigned milliseconds) {
    if(!finishingWorker && milliseconds==1){++tryLockSleeps;return;}
    if(!finishingWorker && milliseconds==5){++traceSleeps;return;}
    assert(milliseconds==5 && finishingWorker && finishingWorker->stopping);
    ++sleepCalls;finishingWorker->worker_running=0;
}

static std::vector<uint8_t> envelope(bool set,unsigned type,size_t bytes) {
    size_t capacity=set?0x3c000:0x3c00;
    std::vector<uint8_t> p(set?GWI_SET_BYTES:GWI_GET_BYTES);
    gwq_w32(p.data(),set?GWI_SET:GWI_GET);gwq_w32(p.data()+4,(uint32_t)bytes);
    memcpy(p.data()+8+capacity,"en0",4);gwq_w32(p.data()+24+capacity,type);
    // These are untrusted user pointers and must never be dereferenced.
    gwq_w64(p.data()+40+capacity,UINT64_MAX);
    return p;
}
struct Fixture {
    IOLock lock;
    giulia_wifi_runtime runtime={};
    IO80211Controller controller;
    IOService interface;
    GiuliaWiFiUserClient client;
    Fixture() {
        runtimeNow=1000;
        runtime.lock=&lock;runtime.ready=1;runtime.powered=1;
        controller.r=&runtime;interface.provider=&controller;client.provider=&controller;
        assert(client.initWithTask(nullptr,nullptr,0));
    }
    ~Fixture() {assert(!lock.locked && allocations.empty());client.free();assert(!locks);}
    IOReturn call(std::vector<uint8_t> &input,void *out,size_t &bytes) {
        IOExternalMethodArguments a;a.structureInput=input.data();a.structureInputSize=input.size();
        a.structureOutput=out;a.structureOutputSize=bytes;
        IOReturn result=client.externalMethod(0,&a,nullptr,nullptr,nullptr);
        bytes=a.structureOutputSize;assert(!lock.locked && allocations.empty());return result;
    }
};

static void selectors_and_validation() {
    Fixture f;
    GiuliaWiFiUserClient invalid;
    assert(!invalid.initWithTask(nullptr,nullptr,1));invalid.free();
    failLock=true;assert(!invalid.initWithTask(nullptr,nullptr,0));failLock=false;
    IOExternalMethodArguments uninitialized;uninitialized.structureOutputSize=24;
    assert(invalid.externalMethod(0,&uninitialized,nullptr,nullptr,nullptr)==kIOReturnNotReady && !uninitialized.structureOutputSize);
    invalid.free();
    assert(f.client.externalMethod(0,nullptr,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
    IOExternalMethodArguments a;
    assert(f.client.externalMethod(99,&a,nullptr,nullptr,nullptr)==kIOReturnUnsupported);
    for(unsigned selector:{1u,5u}) {
        uint8_t out=0xaa;a={};a.structureOutput=&out;a.structureOutputSize=1;
        assert(f.client.externalMethod(selector,&a,nullptr,nullptr,nullptr)==0 && out==(selector==1));
        a.scalarInputCount=1;assert(f.client.externalMethod(selector,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
        a.scalarInputCount=0;a.scalarOutputCount=1;assert(f.client.externalMethod(selector,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
        a.scalarOutputCount=0;a.structureOutputSize=2;assert(f.client.externalMethod(selector,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
    }
    auto input=envelope(false,19,24);uint8_t out[32];memset(out,0xa5,sizeof(out));size_t n=sizeof(out);
    f.runtime.ready=0;assert(f.call(input,out,n)==kIOReturnNotReady && n==0);
    f.runtime.ready=1;f.client.provider=nullptr;n=sizeof(out);
    assert(f.call(input,out,n)==kIOReturnNotReady && n==0);
    f.client.provider=&f.interface;n=sizeof(out);
    assert(f.call(input,out,n)==0 && n==24 && gwq_u32(out+8)==1 && out[24]==0xa5);
    for(size_t index:{size_t(0),size_t(4),size_t(0x3c08)}) {
        auto bad=input;bad[index]=0xff;n=sizeof(out);
        assert(f.call(bad,out,n)==kIOReturnBadArgument);
    }
    a={};a.structureInput=input.data();a.structureInputSize=input.size()-1;a.structureOutput=out;a.structureOutputSize=sizeof(out);
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
    a.structureInputSize=input.size();a.structureOutputSize=0x3c001;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
    assert(f.client.clientClose()==0 && f.client.terminated);
}

static void query_lengths_and_failures() {
    Fixture f;
    // Apple80211Bind's first probe has no input body; the framework still
    // requests the full 256-byte driver-version response through UserClient.
    auto bind=envelope(false,GWI_DRIVER_VERSION,0);uint8_t version[272];memset(version,0xa5,sizeof(version));
    size_t versionBytes=sizeof(version);
    assert(f.call(bind,version,versionBytes)==kIOReturnSuccess && versionBytes==256 && version[0] && version[256]==0xa5);
    memset(version,0xa5,sizeof(version));versionBytes=255;
    assert(f.call(bind,version,versionBytes)==kIOReturnBadArgument && !versionBytes);
    for(auto b:version)assert(b==0xa5);
    const struct {unsigned type;size_t bytes;} cases[]={{12,13},{13,4},{14,12},{15,4},{19,24},{27,0x12d8},{51,3}};
    for(auto c:cases) {
        auto input=envelope(false,c.type,gwi_scalar(c.type)?0:c.bytes);std::vector<uint8_t> out(c.bytes+16,0xa5);size_t n=out.size();
        assert(f.call(input,out.data(),n)==0 && n==c.bytes);
        for(size_t i=c.bytes;i<out.size();i++)assert(out[i]==0xa5);
        n=c.bytes-1;memset(out.data(),0xa5,out.size());
        assert(f.call(input,out.data(),n)!=0 && n==0);
        for(auto b:out)assert(b==0xa5);
        gwq_w32(input.data()+4,(uint32_t)c.bytes+1);n=out.size();
        assert(f.call(input,out.data(),n)==kIOReturnBadArgument && n==0);
    }
    auto input=envelope(false,999,24);uint8_t out[32];memset(out,0xa5,sizeof(out));size_t n=sizeof(out);
    assert(f.call(input,out,n)==kIOReturnUnsupported && n==0);
    for(auto b:out)assert(b==0xa5);
    input=envelope(false,19,24);n=24;
    failAllocation=allocationCalls+1;assert(f.call(input,out,n)==kIOReturnNoMemory);failAllocation=0;
    n=24;failAllocation=allocationCalls+2;assert(f.call(input,out,n)==kIOReturnNoMemory);failAllocation=0;
    gwi_request request={0,19,0,input.data()+8,24};gwi_cursor cursor={};
    assert(f.controller.query(request,out,nullptr,&cursor)==kIOReturnBadArgument);
    n=24;assert(f.controller.query(request,out,&n,nullptr)==kIOReturnBadArgument);
    n=24;assert(f.controller.query(request,nullptr,&n,&cursor)==kIOReturnBadArgument && n==0);
}

static void descriptor_io() {
    Fixture f;auto input=envelope(false,19,24);
    IOMemoryDescriptor in(input.size()),out(32);in.bytes=input;memset(out.bytes.data(),0xa5,out.bytes.size());
    IOExternalMethodArguments a;a.structureInputDescriptor=&in;a.structureOutputDescriptor=&out;a.structureOutputDescriptorSize=32;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==0);
    assert(a.structureOutputSize==0 && a.structureOutputDescriptorSize==24 && gwq_u32(out.bytes.data()+8)==1 && out.bytes[24]==0xa5);
    assert(!in.wireCount && !out.wireCount && in.prepareCalls==1 && in.completeCalls==1 && in.lastPrepareDir==kIODirectionOut);
    assert(out.prepareCalls==1 && out.completeCalls==1 && out.lastPrepareDir==kIODirectionIn);
    // Reject mixed OOL output descriptor with non-zero inband output capacity.
    a.structureOutputSize=32;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument && !a.structureOutputSize && !a.structureOutputDescriptorSize);
    in.failPrepare=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnError && !in.wireCount && !a.structureOutputDescriptorSize && allocations.empty());
    in.failPrepare=false;out.failPrepare=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnError && !out.wireCount && !a.structureOutputDescriptorSize && allocations.empty());
    out.failPrepare=false;
    in.shortRead=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument && !in.wireCount && allocations.empty());
    in.shortRead=false;out.shortWrite=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument && !out.wireCount && allocations.empty());
    out.shortWrite=false;out.bytes.resize(0x3c001);
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument && allocations.empty());
    // OOL output > 4096 bytes (GWI_CHANNELS = 4824 B and GWI_HW_CHANNELS = 254)
    // must report length via structureOutputDescriptorSize only.
    in.bytes=envelope(false,GWI_CHANNELS,GWI_CHANNELS_BYTES);out.bytes.assign(GWI_CHANNELS_BYTES,0xa5);
    a.structureOutputDescriptorSize=GWI_CHANNELS_BYTES;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==0);
    assert(a.structureOutputSize==0 && a.structureOutputDescriptorSize==GWI_CHANNELS_BYTES && gwq_u32(out.bytes.data()+4)==GWW_SCAN_CHANNELS);
    assert(!in.wireCount && !out.wireCount);
    std::vector<uint8_t> expectedChannels=out.bytes;
    for(size_t reqBytes:{size_t(0),size_t(GWI_CHANNELS_BYTES)}) {
        in.bytes=envelope(false,GWI_HW_CHANNELS,reqBytes);out.bytes.assign(GWI_CHANNELS_BYTES,0x5a);
        a.structureOutputDescriptorSize=GWI_CHANNELS_BYTES;
        assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==0);
        assert(a.structureOutputSize==0 && a.structureOutputDescriptorSize==GWI_CHANNELS_BYTES && out.bytes==expectedChannels);
        assert(!in.wireCount && !out.wireCount);
    }
    f.runtime.wmi.bss_count=2;
    for(unsigned i=0;i<2;i++) {
        auto &b=f.runtime.wmi.bss[i];b.frequency=2412;b.ssid_len=1;b.ssid[0]='A'+i;
    }
    in.bytes=envelope(false,11,GWI_SCAN_RESULT_BYTES);out.bytes.resize(GWI_SCAN_RESULT_BYTES);
    out.shortWrite=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument && a.structureOutputSize==0 && a.structureOutputDescriptorSize==0);
    out.shortWrite=false;out.failPrepare=true;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnError && a.structureOutputSize==0 && a.structureOutputDescriptorSize==0);
    out.failPrepare=false;
    assert(f.client.externalMethod(0,&a,nullptr,nullptr,nullptr)==0 && a.structureOutputSize==0 && a.structureOutputDescriptorSize==GWI_SCAN_RESULT_BYTES && out.bytes[0x61]=='A');
    assert(!in.wireCount && !out.wireCount);
}

static void scan_and_power() {
    Fixture f;auto scan=envelope(true,10,GWI_SCAN_REQUEST_BYTES);gwq_w32(scan.data()+8,1);
    std::vector<uint8_t> echo(GWI_SCAN_REQUEST_BYTES+16,0xa5);size_t n=GWI_SCAN_REQUEST_BYTES-1;
    assert(f.call(scan,echo.data(),n)!=0 && n==0 && !f.runtime.scan_pending);
    n=echo.size();assert(f.call(scan,echo.data(),n)==0 && n==GWI_SCAN_REQUEST_BYTES && f.runtime.scan_pending);
    assert(!memcmp(echo.data(),scan.data()+8,n) && echo[n]==0xa5);
    n=echo.size();assert(f.call(scan,echo.data(),n)==kIOReturnBusy && n==0);
    auto power=envelope(true,19,24);gwq_w32(power.data()+8,1);gwq_w32(power.data()+12,1);
    n=24;assert(f.call(power,echo.data(),n)==kIOReturnBusy && f.runtime.powered);
    f.runtime.scan_pending=0;n=0;assert(f.call(power,nullptr,n)==0 && !f.runtime.powered);
    n=0;assert(f.call(scan,nullptr,n)==kIOReturnNotReady && !f.runtime.scan_pending);
    gwq_w32(power.data()+16,1);n=24;assert(f.call(power,echo.data(),n)==0 && f.runtime.powered);
    gwq_w32(power.data()+16,2);n=24;assert(f.call(power,echo.data(),n)==kIOReturnBadArgument && f.runtime.powered);
    f.runtime.wmi.bss_count=2;
    for(unsigned i=0;i<2;i++) {
        auto &b=f.runtime.wmi.bss[i];b.frequency=i?5180:2412;b.ssid_len=1;b.ssid[0]='A'+i;b.timestamp=900;
    }
    auto get=envelope(false,11,GWI_SCAN_RESULT_BYTES);n=echo.size();
    assert(f.call(get,echo.data(),n)==0 && n==GWI_SCAN_RESULT_BYTES && echo[0x61]=='A');
    n=echo.size();assert(f.call(get,echo.data(),n)==0 && echo[0x61]=='B');
    n=echo.size();assert(f.call(get,echo.data(),n)==0xe0820446u && n==0);
    n=0;assert(f.call(scan,nullptr,n)==0);f.runtime.scan_pending=0;
    n=echo.size();assert(f.call(get,echo.data(),n)==0 && echo[0x61]=='A');
    f.runtime.wmi.scanning=1;n=echo.size();assert(f.call(get,echo.data(),n)==kIOReturnBusy && n==0);
}

static void mapping_ownership_and_boundaries() {
    giulia_wifi_runtime r={};r.pci.bar_base=0x60400000;r.pci.bar_bytes=0x200000;
    for(unsigned id=0;id<GWMAP_REGIONS;id++) {
        uint64_t physical=0;size_t bytes=0;assert(gwmap_resource(id,r.pci.bar_base,r.pci.bar_bytes,&physical,&bytes));
        auto address=gw_map_region(&r,id);assert(address && r.mmio_memory[id]->physical==physical);
        assert(r.mmio_maps[id]->getLength()==bytes);
        unsigned calls=descriptorCalls;assert(gw_map_region(&r,id)==address && descriptorCalls==calls);
        gw_write_region(&r,id,0,0xaabbccdd);gw_write_region(&r,id,bytes-4,0x12345678);
        assert(gw_read_region(&r,id,0)==0xaabbccdd && gw_read_region(&r,id,bytes-4)==0x12345678);
        for(size_t offset:{size_t(1),bytes-3,bytes,SIZE_MAX}) {
            r.mapping_error=0;assert(gw_read_region(&r,id,offset)==UINT32_MAX && r.mapping_error);
            gw_write_region(&r,id,offset,0);assert(gw_read_region(&r,id,0)==0xaabbccdd);
        }
    }
    assert(maps==GWMAP_REGIONS && descriptors==GWMAP_REGIONS);
    r.mapping_error=0;assert(!gw_map_region(&r,GWMAP_REGIONS));
    assert(gw_read_region(&r,GWMAP_REGIONS,0)==UINT32_MAX && r.mapping_error);
    assert(!gw_map_region(nullptr,0));
    r.root=r.config=r.parf=r.smmu=r.bar=1;for(auto &a:r.link_maps)a=1;
    releases.clear();gw_unmap_regions(&r);
    assert(!maps && !descriptors && !r.root && !r.config && !r.parf && !r.smmu && !r.bar);
    for(auto a:r.link_maps)assert(!a);
    assert(releases.size()==2*GWMAP_REGIONS);
    for(unsigned i=0;i<GWMAP_REGIONS;i++) {
        uint64_t physical=0;size_t bytes=0;assert(gwmap_resource(GWMAP_REGIONS-1-i,r.pci.bar_base,r.pci.bar_bytes,&physical,&bytes));
        assert(releases[2*i]==std::make_pair('m',physical));
        assert(releases[2*i+1]==std::make_pair('d',physical));
    }
    auto count=releases.size();gw_unmap_regions(&r);assert(releases.size()==count);
    for(unsigned fail=0;fail<GWMAP_REGIONS;fail++) {
        failDescriptor=descriptorCalls+fail+1;
        for(unsigned id=0;id<=fail;id++)assert(bool(gw_map_region(&r,id))==(id<fail));
        failDescriptor=0;gw_shutdown(&r);assert(!maps && !descriptors);
        failMap=mapCalls+fail+1;
        for(unsigned id=0;id<=fail;id++)assert(bool(gw_map_region(&r,id))==(id<fail));
        failMap=0;gw_shutdown(&r);assert(!maps && !descriptors);
    }
    for(badMapping=1;badMapping<=3;badMapping++) {
        assert(!gw_map_region(&r,GWMAP_ROOT));assert(!maps && !descriptors && !r.mmio_maps[GWMAP_ROOT] && !r.mmio_memory[GWMAP_ROOT]);
    }
    badMapping=0;
    for(unsigned id:{unsigned(GWMAP_ROOT),unsigned(GWMAP_QMP),unsigned(GWMAP_IPCC)})assert(gw_map_region(&r,id));
    r.qmp_retained=1;gw_shutdown(&r);
    assert(maps==2 && descriptors==2 && r.mmio_maps[GWMAP_QMP] && r.mmio_maps[GWMAP_IPCC] && !r.mmio_maps[GWMAP_ROOT]);
    r.qmp_retained=0;gw_shutdown(&r);assert(!maps && !descriptors);
}

static void allocation_and_shutdown() {
    for(unsigned failure=0;failure<=6;failure++) {
        giulia_wifi_runtime r={};
        if(failure==1 || failure==2)failBuffer=bufferCalls+failure;
        badBuffer=failure>=3?failure-2:0;
        bool ok=gw_allocate(&r);assert(ok==(failure==0));
        if(ok)assert(r.memory && r.arena && r.tables && r.dma.cpu==(uintptr_t)r.memory && r.dma.allocated==GW_ALLOC_START);
        failBuffer=badBuffer=0;gw_shutdown(&r);
        assert(!buffers && !r.arena && !r.tables && !r.memory && !r.dma.cpu);
    }
    // Uncertain DMA retains both physical backing and MMIO; safe shutdown
    // subsequently tears them down in the same production path.
    for(unsigned reason=0;reason<2;reason++) {
        giulia_wifi_runtime r={};assert(gw_allocate(&r));assert(gw_map_region(&r,GWMAP_ROOT));
        r.quarantine=reason==0;r.mhi.quarantined=reason==1;gw_shutdown(&r);
        assert(buffers==2 && maps==1 && descriptors==1 && r.memory && r.dma.cpu);
        r.quarantine=r.mhi.quarantined=0;gw_shutdown(&r);assert(!buffers && !maps && !descriptors);
    }
    // After gwm_fail() resets MHI (mhi.error!=0, bus_master==0), gw_shutdown() must
    // quarantine active CE/DP instead of poking UMAC/CE BAR windows mid-reset.
    {
        giulia_wifi_runtime r={};assert(gw_allocate(&r));assert(gw_map_region(&r,GWMAP_ROOT));
        r.mhi.error=GWM_REGISTER;r.mhi.bus_master=0;r.ce.active=1;r.dp.prepared=1;
        gw_shutdown(&r);
        assert(r.quarantine==1 && buffers==2 && maps==1 && descriptors==1);
        r.ce.active=0;r.dp.prepared=0;r.quarantine=0;r.mhi.error=0;
        gw_shutdown(&r);assert(!buffers && !maps && !descriptors);
    }
    // Provider destruction reclaims failed startup allocations; asynchronous
    // users/QMP/DMA keep the runtime alive until their ownership is resolved.
    for(unsigned reason=0;reason<6;reason++) {
        IO80211Controller c;c.r=(giulia_wifi_runtime *)IOMallocZeroData(sizeof(*c.r));
        c.r->lock=IOLockAlloc();assert(gw_map_region(c.r,GWMAP_ROOT));
        if(reason==1)c.r->quarantine=1;
        if(reason==2)c.r->mhi.quarantined=1;
        if(reason==3)c.r->interface=(void *)1;
        if(reason==4)c.r->qmp_retained=1;
        if(reason==5)c.r->translation.quarantined=1;
        c.free();assert(bool(c.r)==bool(reason));
        if(reason) {
            assert(maps==1 && descriptors==1);c.r->quarantine=c.r->mhi.quarantined=c.r->qmp_retained=c.r->translation.quarantined=0;c.r->interface=nullptr;c.free();
        }
        assert(!c.r && allocations.empty() && !maps && !descriptors);
    }
}

static void mhi_aperture() {
    giulia_wifi_runtime r={};r.pci.bar_base=0x60400000;r.pci.bar_bytes=0x200000;
    assert(gw_map_region(&r,GWMAP_BAR));
    for(size_t offset:{size_t(0),size_t(GWMAP_BAR_DIRECT_BYTES-4)}) {
        gm_write(&r,(uint32_t)offset,0x12345678);
        assert(!r.mapping_error && gm_read(&r,(uint32_t)offset)==0x12345678);
    }
    gw_write_region(&r,GWMAP_BAR,GWMAP_BAR_DIRECT_BYTES,0xabcdef01);
    for(uint32_t offset:{uint32_t(1),GWMAP_BAR_DIRECT_BYTES-3,GWMAP_BAR_DIRECT_BYTES,UINT32_MAX}) {
        r.mapping_error=0;assert(gm_read(&r,offset)==UINT32_MAX && r.mapping_error);
        r.mapping_error=0;gm_write(&r,offset,0);assert(r.mapping_error);
        assert(gw_read_region(&r,GWMAP_BAR,GWMAP_BAR_DIRECT_BYTES)==0xabcdef01);
    }
    gw_shutdown(&r);assert(!maps && !descriptors);
}

static void service_lifecycle() {
    Fixture f;f.runtime.owner=&f.controller;f.runtime.service=new IO80211Interface;
    FakeIfnet interface{&f.runtime};f.runtime.interface=&interface;
    gw_unpublish(&f.runtime);
    assert(!f.runtime.service && serviceTerminations==1 && serviceDetaches==1 && serviceReleases==1);
    assert(interface.detachCalls==1 && !interface.releaseCalls && f.runtime.interface==&interface);
    // Detach completion may arrive later and owns exactly one provider release.
    gn_detached(&interface);
    assert(!f.runtime.interface && interface.releaseCalls==1 && f.controller.releaseCalls==1);
    gw_unpublish(&f.runtime);assert(interface.detachCalls==1 && serviceReleases==1);
    f.runtime.worker_running=1;finishingWorker=&f.runtime;
    f.controller.stop(nullptr);
    assert(f.runtime.stopping && !f.runtime.worker_running && sleepCalls==1 && f.controller.stopCalls==1);
    finishingWorker=nullptr;
    f.controller.stop(nullptr);assert(sleepCalls==1 && f.controller.stopCalls==2);
}

static void concurrent_client_requests() {
    Fixture f;f.runtime.wmi.bss_count=2;
    for(unsigned i=0;i<2;i++) {
        auto &b=f.runtime.wmi.bss[i];b.frequency=2412;b.ssid_len=1;b.ssid[0]='A'+i;
    }
    auto input=envelope(false,11,GWI_SCAN_RESULT_BYTES);
    IOMemoryDescriptor first(GWI_SCAN_RESULT_BYTES),second(GWI_SCAN_RESULT_BYTES);
    std::atomic<bool> entered{false},allow{false},secondFinished{false};
    first.writeEntered=&entered;first.allowWrite=&allow;
    IOExternalMethodArguments a,b;a.structureInput=b.structureInput=input.data();
    a.structureInputSize=b.structureInputSize=input.size();
    a.structureOutputDescriptor=&first;b.structureOutputDescriptor=&second;
    IOReturn r1=kIOReturnError,r2=kIOReturnError;
    unsigned priorWaits=lockWaits.load();
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    std::thread one([&]{r1=f.client.externalMethod(0,&a,nullptr,nullptr,nullptr);});
    while(!entered.load() && std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
    assert(entered.load());
    std::thread two([&]{r2=f.client.externalMethod(0,&b,nullptr,nullptr,nullptr);secondFinished=true;});
    while(lockWaits.load()==priorWaits && std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
    assert(lockWaits.load()>priorWaits && !secondFinished.load());
    allow=true;one.join();two.join();
    assert(r1==0 && r2==0 && a.structureOutputSize==0 && b.structureOutputSize==0 &&
        a.structureOutputDescriptorSize==GWI_SCAN_RESULT_BYTES && b.structureOutputDescriptorSize==GWI_SCAN_RESULT_BYTES);
    assert(!first.wireCount && !second.wireCount && first.bytes[0x61]=='A' && second.bytes[0x61]=='B');
}

static void terminal_scan_and_bss() {
    Fixture f;auto &r=f.runtime;
    assert(gw_terminal_queue_scan(nullptr,1)==1);
    assert(gw_terminal_queue_scan(&r,2)==1);
    assert(gw_terminal_queue_scan(&r,1)==1); // network_available == 0 -> not ready
    r.network_available=1;r.powered=0;assert(gw_terminal_queue_scan(&r,1)==1);
    r.powered=1;r.ready=0;assert(gw_terminal_queue_scan(&r,1)==1);
    r.ready=1;r.stopping=1;assert(gw_terminal_queue_scan(&r,1)==1);
    r.stopping=0;r.wmi.scanning=1;assert(gw_terminal_queue_scan(&r,1)==2);
    r.wmi.scanning=0;r.join_pending=1;assert(gw_terminal_queue_scan(&r,1)==2);
    r.join_pending=0;
    // Active broadcast scan queued cleanly; duplicate while pending returns busy (2).
    assert(gw_terminal_queue_scan(&r,1)==0);
    assert(r.scan_pending==1 && r.scan_request.active==1 && !r.scan_request.ssid_count &&
           !r.scan_request.bssid_count && !r.scan_request.frequency_count);
    assert(gw_terminal_queue_scan(&r,0)==2);
    // Passive scan queued cleanly after clearing pending.
    r.scan_pending=0;assert(gw_terminal_queue_scan(&r,0)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0);
    // Band-isolated passive scans partition the 22-channel list exactly (3/13/4/5)
    // and Wave 19A/21A add single-channel 5180, 11a-only 5 GHz, hdr_only/cap500,
    // full 9-channel 5 GHz (band 10), 22-channel dual-band (band 11), and chan_list_full.
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,12)==1);
    assert(gw_terminal_queue_scan_band(&r,0,1)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.scan_request.frequency_count==3 &&
           r.scan_request.frequencies[0]==2412 && r.scan_request.frequencies[1]==2437 &&
           r.scan_request.frequencies[2]==2462);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,2)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.scan_request.frequency_count==13 &&
           r.scan_request.frequencies[0]==2412 && r.scan_request.frequencies[12]==2472);
    for(unsigned i=0;i<13;i++)assert(r.scan_request.frequencies[i]==(uint16_t)(2412u+i*5u));
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,3)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.scan_request.frequency_count==4 &&
           r.scan_request.frequencies[0]==5180 && r.scan_request.frequencies[1]==5200 &&
           r.scan_request.frequencies[2]==5220 && r.scan_request.frequencies[3]==5240);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,4)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.scan_request.frequency_count==5 &&
           r.scan_request.frequencies[0]==5745 && r.scan_request.frequencies[1]==5765 &&
           r.scan_request.frequencies[2]==5785 && r.scan_request.frequencies[3]==5805 &&
           r.scan_request.frequencies[4]==5825);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,5)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.scan_request.frequency_count==1 && r.scan_request.frequencies[0]==5180);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,6)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==2u &&
           r.scan_request.frequency_count==4 && r.scan_request.frequencies[0]==5180 &&
           r.scan_request.frequencies[3]==5240);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,7)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==2u &&
           r.wmi.rx_7001_mode==GWW_7001_NORMAL &&
           r.scan_request.frequency_count==5 && r.scan_request.frequencies[0]==5745 &&
           r.scan_request.frequencies[4]==5825);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,8)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.wmi.rx_7001_mode==GWW_7001_HDR_ONLY &&
           r.scan_request.frequency_count==4 && r.scan_request.frequencies[0]==5180 &&
           r.scan_request.frequencies[3]==5240);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,9)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.wmi.rx_7001_mode==GWW_7001_CAP500 &&
           r.scan_request.frequency_count==4 && r.scan_request.frequencies[0]==5180 &&
           r.scan_request.frequencies[3]==5240);
    // Normal scan commands reset rx_7001_mode cleanly back to GWW_7001_NORMAL.
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,3)==0 && r.wmi.rx_7001_mode==GWW_7001_NORMAL);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,8)==0 && r.wmi.rx_7001_mode==GWW_7001_HDR_ONLY);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,1)==0 && r.wmi.rx_7001_mode==GWW_7001_NORMAL);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,9)==0 && r.wmi.rx_7001_mode==GWW_7001_CAP500);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,2)==0 && r.wmi.rx_7001_mode==GWW_7001_NORMAL);
    // Wave 21A: wifi.scan_5g_all (band 10, 9 non-DFS CN 5 GHz channels) and wifi.scan_dual (band 11, 22 channels).
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,10)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.wmi.rx_7001_mode==GWW_7001_NORMAL && r.scan_request.frequency_count==9u);
    {
        const uint16_t exp5g[9]={5180,5200,5220,5240,5745,5765,5785,5805,5825};
        for(unsigned i=0;i<9u;i++)assert(r.scan_request.frequencies[i]==exp5g[i]);
    }
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,11)==0);
    assert(r.scan_pending==1 && r.scan_request.active==0 && r.scan_chan_list_req==1u &&
           r.wmi.rx_7001_mode==GWW_7001_NORMAL && r.scan_request.frequency_count==GWW_SCAN_CHANNELS &&
           GWW_SCAN_CHANNELS==22u);
    for(unsigned i=0;i<GWW_SCAN_CHANNELS;i++)assert(r.scan_request.frequencies[i]==gww_scan_frequencies[i]);
    r.scan_pending=0;assert(gw_terminal_queue_scan_band(&r,0,12)==1);
    r.scan_pending=0;r.scan_chan_list_req=0u;assert(gw_terminal_queue_chan_list_full(&r)==0);
    assert(!r.scan_pending && r.scan_chan_list_req==1u);
    r.scan_pending=1;assert(gw_terminal_queue_chan_list_full(&r)==2);
    r.scan_pending=0;r.scan_chan_list_req=0u;
    assert(!f.lock.locked);
    // BSS snapshot handles empty, hidden, non-printable and >32 entries without holding lock or overflowing.
    gw_log_bss_snapshot(&r,"empty");assert(!f.lock.locked);
    r.wmi.bss_count=36;r.wmi.scan_id=0xa005;
    for(unsigned i=0;i<36;i++) {
        auto &b=r.wmi.bss[i];
        b.frequency=(uint16_t)(i%2?5180:2412);b.rssi=(int16_t)(-40-(int)i);b.noise=-127;b.beacon=100;b.capability=0x11;
        b.bssid[0]=2;b.bssid[5]=(uint8_t)i;
        if(i==0){b.ssid_len=0;}
        else if(i==1){b.ssid_len=4;b.ssid[0]='A';b.ssid[1]=0x01;b.ssid[2]=0x7f;b.ssid[3]='Z';}
        else {b.ssid_len=3;b.ssid[0]='A';b.ssid[1]='P';b.ssid[2]=(uint8_t)('0'+(i%10));}
    }
    r.wmi.scan_ev_log_count=GWW_SCAN_EV_LOG_MAX+2u;
    for(unsigned i=0;i<GWW_SCAN_EV_LOG_MAX;i++)r.wmi.scan_ev_log[i]={i==0?1u:8u,7,2412u+i*5u,0xa001,0xa005,0};
    gw_log_bss_snapshot(&r,"terminal");assert(!f.lock.locked);
    // When r->lock is held by a stalled worker, bounded IOLockTryLock returns lock-busy (3) without deadlocking.
    IOLockLock(&f.lock);
    unsigned priorSleeps=tryLockSleeps;
    assert(gw_terminal_queue_scan(&r,1)==3 && tryLockSleeps-priorSleeps==200u);
    priorSleeps=tryLockSleeps;
    gw_log_bss_snapshot(&r,"stalled");
    assert(tryLockSleeps-priorSleeps==200u && f.lock.locked);
    IOLockUnlock(&f.lock);
    gw_notice(&r,0,0xa005);assert(r.scan_dump_pending==1 && r.scan_notice_pending==1);
    // Immediate post-RX step, CE sub-step, and pre-parse WMI event traces
    // update scan_step, skip empty READ_HP polls, flush with IOSleep(5),
    // and share a strict 64-line cap.
    r.post_rx_trace_active=0;r.post_rx_step_trace_active=0;r.post_rx_trace_lines=0;traceSleeps=0;
    gw_post_rx_trace(&r,3u);gc_trace(&r,GWC_TRACE_READ_HP,2u,0u,1u,0u);gw_wmi_event_trace(&r,0x7001u,388u);
    assert(r.scan_step==3u && !r.post_rx_trace_lines && !traceSleeps);
    r.post_rx_trace_active=1;
    // Empty READ_HP (tail == head) and inactive step trace consume zero lines.
    gw_post_rx_trace(&r,2u);gc_trace(&r,GWC_TRACE_READ_HP,2u,5u,5u,0u);
    assert(r.scan_step==2u && !r.post_rx_trace_lines && !traceSleeps);
    // Non-empty READ_HP, pre-parse WMI event trace, and active step trace log cleanly.
    r.post_rx_step_trace_active=1;
    gw_post_rx_trace(&r,3u);
    gc_trace(&r,GWC_TRACE_READ_HP,2u,5u,6u,0u);
    gw_wmi_event_trace(&r,0x7001u,388u);
    assert(r.post_rx_trace_lines==3u && traceSleeps==3u);
    for(unsigned i=0;i<80;i++)gc_trace(&r,(i%7u)+1u,2u,i,i+1u,388u);
    assert(r.post_rx_trace_lines==64u && traceSleeps==64u);
    // Dedicated 0x7001 step trace: normal mode logs only compact HDR lines capped at 12;
    // diagnostic modes (hdr_only/cap500) keep full breadcrumbs capped at 96;
    // neither consumes the shared 64-line post_rx_trace_lines budget.
    uint8_t sample16[16]={0x80,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0x02,0x11,0x22,0x33,0x44,0x55};
    r.post_rx_trace_active=0;r.wmi_7001_trace_lines=0;traceSleeps=0;r.wmi.rx_7001_mode=GWW_7001_NORMAL;
    gw_wmi_7001_trace(&r,GWW_7001_STEP_HDR,44u,32u,388u,0u,-64,5220u,NULL,0u);
    assert(!r.wmi_7001_trace_lines && !traceSleeps);
    r.post_rx_trace_active=1;
    // Normal mode skips non-HDR breadcrumbs and caps compact HDR lines at 12.
    gw_wmi_7001_trace(&r,GWW_7001_STEP_TLV44_OK,508u,68u,0u,0u,0,0u,NULL,0u);
    gw_wmi_7001_trace(&r,GWW_7001_STEP_FRAME16,0u,0u,0u,0u,0,0u,sample16,16u);
    assert(!r.wmi_7001_trace_lines && !traceSleeps && r.post_rx_trace_lines==64u);
    for(unsigned i=0;i<20;i++)gw_wmi_7001_trace(&r,GWW_7001_STEP_HDR,44u,32u,388u,0u,-64,5220u,NULL,0u);
    assert(r.wmi_7001_trace_lines==12u && traceSleeps==12u && r.post_rx_trace_lines==64u);
    // Diagnostic modes preserve full breadcrumbs up to 96 lines.
    for(unsigned mode:{(unsigned)GWW_7001_HDR_ONLY,(unsigned)GWW_7001_CAP500}) {
        r.wmi.rx_7001_mode=mode;r.wmi_7001_trace_lines=0;traceSleeps=0;
        gw_wmi_7001_trace(&r,GWW_7001_STEP_HDR,44u,32u,388u,0u,-64,5220u,NULL,0u);
        gw_wmi_7001_trace(&r,GWW_7001_STEP_FRAME16,0u,0u,0u,0u,0,0u,sample16,16u);
        assert(r.wmi_7001_trace_lines==2u && traceSleeps==2u && r.post_rx_trace_lines==64u);
        for(unsigned i=0;i<120;i++)gw_wmi_7001_trace(&r,GWW_7001_STEP_TLV44_OK,508u,68u,0u,0u,0,0u,NULL,0u);
        assert(r.wmi_7001_trace_lines==96u && traceSleeps==96u && r.post_rx_trace_lines==64u);
    }
    r.wmi.rx_7001_mode=GWW_7001_NORMAL;
    r.post_rx_trace_active=0;r.post_rx_step_trace_active=0;
}

#include "ios16_wifi_network_runtime.inc"
#include "ios16_wifi_network_rsn.inc"
#include "ios16_wifi_network_security.inc"
#include "ios16_wifi_network_session.inc"
#include "ios16_wifi_network_traffic.inc"

static void gc_offset_window_cache() {
    giulia_wifi_runtime r={};r.pci.bar_base=0x60400000;r.pci.bar_bytes=0x200000;
    assert(gw_map_region(&r,GWMAP_BAR));
    // Low fixed aperture (<0x80000) never touches BAR window register.
    gw_write_region(&r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG,0x00000000u);
    assert(gc_offset(&r,0x00048u)==0x00048u && !r.bar_window_valid && !r.mapping_error);
    // First windowed access reads 0x310c once, programs window 1, caches it.
    assert(gc_offset(&r,0x080000u)==0x080000u && !r.mapping_error);
    assert(r.bar_window_valid==1 && r.bar_window_cached==0x40000001u && r.last_bar_off==0x080000u);
    assert(gw_read_region(&r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG)==0x40000001u);
    // Same-window access must NOT read or write 0x310c.
    gw_write_region(&r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG,0x12345678u);
    assert(gc_offset(&r,0x080100u)==0x080100u && !r.mapping_error && r.last_bar_off==0x080100u);
    assert(gw_read_region(&r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG)==0x12345678u);
    // Switching to window 2 programs 0x310c and updates cache.
    assert(gc_offset(&r,0x100000u)==0x080000u && !r.mapping_error && r.last_bar_off==0x100000u);
    assert(r.bar_window_cached==0x40000002u && gw_read_region(&r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG)==0x40000002u);
    // Shutdown clears cached window state so post-reset accesses re-read 0x310c.
    gw_shutdown(&r);
    assert(!r.bar_window_valid && !r.bar_window_cached && !maps && !descriptors);
}

static void terminal_join_leave_and_link() {
    // IEEE 802.11i PBKDF2-HMAC-SHA1 test vector: password="password", salt="IEEE", 4096 rounds.
    const uint8_t ieee_pass[8]={'p','a','s','s','w','o','r','d'};
    const uint8_t ieee_salt[4]={'I','E','E','E'};
    const uint8_t ieee_expected[32]={
        0xf4,0x2c,0x6f,0xc5,0x2d,0xf0,0xeb,0xef,0x9e,0xbb,0x4b,0x90,0xb3,0x8a,0x5f,0x90,
        0x2e,0x83,0xfe,0x1b,0x13,0x5a,0x70,0xe2,0x3a,0xed,0x76,0x2e,0x97,0x10,0xa1,0x2e
    };
    uint8_t pmk[32]={};
    assert(gw_pbkdf2_sha1(ieee_pass,8,ieee_salt,4,4096,pmk)==0);
    assert(memcmp(pmk,ieee_expected,32)==0);
    assert(gw_pbkdf2_sha1(ieee_pass,7,ieee_salt,4,4096,pmk)==-1);
    assert(gw_pbkdf2_sha1(ieee_pass,8,ieee_salt,0,4096,pmk)==-1);

    // Parse bounds: SSID 1..32, optional passphrase 8..63 printable ASCII, max 2 args.
    uint8_t ssid[32]={},pass[63]={};unsigned sl=0,pl=0,hp=0;
    assert(gw_terminal_parse_join("wifi.join OpenNet",ssid,&sl,pass,&pl,&hp)==0);
    assert(sl==7 && !hp && !pl && !memcmp(ssid,"OpenNet",7));
    assert(gw_terminal_parse_join("wifi.join HomeWiFi supersecret",ssid,&sl,pass,&pl,&hp)==0);
    assert(sl==8 && hp && pl==11 && !memcmp(ssid,"HomeWiFi",8) && !memcmp(pass,"supersecret",11));
    assert(gw_terminal_parse_join("wifi.join",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join   ",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join HomeWiFi short",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join HomeWiFi secret123 extra",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join 123456789012345678901234567890123",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join A\x01""B",ssid,&sl,pass,&pl,&hp)==-1);
    assert(gw_terminal_parse_join("wifi.join HomeWiFi 1234567890123456789012345678901234567890123456789012345678901234",ssid,&sl,pass,&pl,&hp)==-1);

    // Runtime fixture with CN regulatory channels and four test BSS entries.
    Fixture f;auto &r=f.runtime;
    r.ready=1;r.powered=1;r.network_available=1;r.station.phase=GWT_IDLE;
    r.wmi.regulatory={};r.wmi.regulatory.valid=1;r.wmi.regulatory.count=2;
    r.wmi.regulatory.min_bw[0]=20;r.wmi.regulatory.max_bw[0]=160;
    r.wmi.regulatory.min_bw[1]=20;r.wmi.regulatory.max_bw[1]=160;
    r.wmi.regulatory.rules[0]={2402,2482,20,20,0,0};
    r.wmi.regulatory.rules[1]={5170,5835,20,20,0,0};
    runtimeNow=10000;
    const uint8_t rates_ie[10]={1,8,0x82,0x84,0x8b,0x96,0x0c,0x12,0x18,0x24};
    // RSN IE: WPA2-PSK (CCMP-128, AKM 00-0f-ac:2, MFPC=1).
    const uint8_t rsn_wpa2[22]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0x80,0};
    // RSN IE: WPA3-SAE (CCMP-128, AKM 00-0f-ac:8, MFPC=1|MFPR=1).
    const uint8_t rsn_sae[22]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,8,0xc0,0};
    // RSN IE: WPA2/WPA3 transition (CCMP-128, AKM 2 + AKM 8, MFPC=1).
    const uint8_t rsn_trans[26]={48,24,1,0,0,15,172,4,1,0,0,15,172,4,2,0,0,15,172,2,0,15,172,8,0x80,0};
    r.wmi.bss_count=4;
    auto init_bss=[&](unsigned idx,const char *name,uint16_t freq,uint16_t cap,int16_t rssi,uint64_t ts,const uint8_t *rsn,size_t rsn_n) {
        auto &b=r.wmi.bss[idx];b={};b.frequency=freq;b.beacon=100;b.capability=cap;b.rssi=rssi;b.timestamp=ts;
        b.bssid[0]=0x02;b.bssid[5]=(uint8_t)(idx+1);
        b.ssid_len=(uint8_t)strlen(name);memcpy(b.ssid,name,b.ssid_len);
        b.rate_count=8;memcpy(b.rates,rates_ie+2,8);
        size_t at=0;b.ie[at++]=0;b.ie[at++]=b.ssid_len;memcpy(b.ie+at,b.ssid,b.ssid_len);at+=b.ssid_len;
        memcpy(b.ie+at,rates_ie,sizeof(rates_ie));at+=sizeof(rates_ie);
        if(rsn && rsn_n){memcpy(b.ie+at,rsn,rsn_n);at+=rsn_n;}
        b.ie_bytes=(uint16_t)at;
    };
    init_bss(0,"OpenNet",2412,0x01,-55,9500,nullptr,0);
    init_bss(1,"Wpa2Net",2437,0x11,-48,9500,rsn_wpa2,sizeof(rsn_wpa2));
    init_bss(2,"SaeNet",5180,0x11,-60,9500,rsn_sae,sizeof(rsn_sae));
    init_bss(3,"TransNet",2462,0x11,-50,100,rsn_trans,sizeof(rsn_trans)); // stale > 30s if now=40000

    unsigned sec=99;
    // Missing BSS returns 4.
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"Ghost",5,nullptr,0,0,&sec)==4);
    // Open join queues GWT_OPEN with fresh join_request.
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"OpenNet",7,nullptr,0,0,&sec)==0);
    assert(sec==GWT_OPEN && r.join_pending==GWN_JOIN_SELECT && r.join.security==GWT_OPEN &&
           r.join_deadline==runtimeNow+45000 && r.net_result==GWN_RESULT_PENDING && !r.join_automatic);
    assert(r.join_request.bss.frequency==2412 && !r.lock->locked);
    // Busy returns 2.
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"OpenNet",7,nullptr,0,0,&sec)==2);
    // WPA2-PSK join derives PMK outside lock and sets has_pmk=1.
    r.join_pending=0;
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"Wpa2Net",7,(const uint8_t *)"pass1234",8,1,&sec)==0);
    assert(sec==GWT_WPA2_CCMP && r.join_pending==GWN_JOIN_SELECT && r.join.has_pmk==1 && !r.join.password_bytes);
    uint8_t exp_wpa2[32]={};
    assert(gw_pbkdf2_sha1((const uint8_t *)"pass1234",8,(const uint8_t *)"Wpa2Net",7,4096,exp_wpa2)==0);
    assert(memcmp(r.join.pmk,exp_wpa2,32)==0);
    // WPA3-SAE join stores password for SAE and does not set has_pmk.
    r.join_pending=0;
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"SaeNet",6,(const uint8_t *)"sae-pass!",9,1,&sec)==0);
    assert(sec==GWT_WPA3_SAE && !r.join.has_pmk && r.join.password_bytes==9 && !memcmp(r.join.password,"sae-pass!",9));
    // Stale transition BSS still detects WPA2-PSK so worker can run directed scan.
    r.join_pending=0;runtimeNow=40000;
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"TransNet",8,(const uint8_t *)"transpass",9,1,&sec)==0);
    assert(sec==GWT_WPA2_CCMP && r.join_pending==GWN_JOIN_SELECT && r.join.has_pmk==1);
    // wifi.leave sets disconnect_pending=3, forgets profile, clears tx_queue.
    r.profile_valid=1;r.tx_queue.count=1;r.dp.authorized=1;r.dp.peer_mapped=1;
    assert(gw_terminal_queue_leave(&r)==0);
    assert(r.disconnect_pending==3u && !r.profile_valid && !r.tx_queue.count && !r.dp.authorized && !r.lock->locked);
    // wifi.link logs cleanly both unlocked and when lock is busy.
    gw_terminal_log_link(&r);assert(!r.lock->locked);
    IOLockLock(r.lock);
    unsigned priorSleeps=tryLockSleeps;
    assert(gw_terminal_queue_leave(&r)==3 && tryLockSleeps-priorSleeps==200u);
    priorSleeps=tryLockSleeps;
    assert(gw_terminal_queue_join(&r,(const uint8_t *)"OpenNet",7,nullptr,0,0,&sec)==3 && tryLockSleeps-priorSleeps==200u);
    priorSleeps=tryLockSleeps;
    gw_terminal_log_link(&r);
    assert(tryLockSleeps-priorSleeps==200u && r.lock->locked);
    IOLockUnlock(r.lock);
}

int main() {
    mapping_ownership_and_boundaries();gc_offset_window_cache();allocation_and_shutdown();
    mhi_aperture();
    service_lifecycle();
    selectors_and_validation();query_lengths_and_failures();descriptor_io();scan_and_power();
    concurrent_client_requests();terminal_scan_and_bss();
    network_dma_mapping();network_queries();network_packets();network_shutdown();network_ioctls();network_extended_queries();network_native_abi();
    network_rsn_bridge();
    network_security_bridge();
    network_session_paths();
    network_traffic_bridge();
    terminal_join_leave_and_link();
    puts("Actual Wi-Fi runtime passed: mapping/lifecycle/query/concurrency, station sessions, BSD TX/RX, EAPOL isolation, RSN/key-ACK/TCL, SAE/PMF and secret/queue teardown");
}
