/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef GIULIA_GPU_TERMINAL_H
#define GIULIA_GPU_TERMINAL_H
/* The USB command path only touches this static mailbox, never an IOService
 * pointer or an MMIO mapping. Repeated pending requests coalesce. Closing
 * excludes new requests until the old owner has joined its retained worker. */
enum { GGT_STATUS=1, GGT_OBSERVE=2, GGT_ACTIVE=4, GGT_CLOSING=8 };
enum { GGT_HFI_PIN=16, GGT_HFI_STATUS=32, GGT_HFI_QUERY=64,
    GGT_HFI_POLL=128, GGT_HFI_LOG=256,
    GGT_GMU_LOAD=512, GGT_GMU_START=1024, GGT_GMU_STATUS=2048,
    GGT_STACK=4096, GGT_SHARE=8192,
    GGT_CMDDB=16384, GGT_GMU_PROBE=32768, GGT_A750_START=65536, GGT_A750_RING=131072, GGT_A750_IB1=262144,
    GGT_A750_ONLINE=524288, GGT_A750_OFFLINE=1048576,
    GGT_A750_BLIT=2097152, GGT_A750_UABI_SMOKE=4194304, GGT_A750_COMPUTE=8388608, GGT_A750_DRAW3D=16777216, GGT_A750_TEX=33554432, GGT_A750_PRESENT=67108864, GGT_A750_PRESENT_CLEAR=134217728, GGT_A750_UC_SMOKE=268435456, GGT_A750_UC_COMPUTE=536870912,
    GGT_HFI_COMMANDS=GGT_HFI_PIN|GGT_HFI_STATUS|GGT_HFI_QUERY|GGT_HFI_POLL|GGT_HFI_LOG,
    GGT_GMU_COMMANDS=GGT_GMU_LOAD|GGT_GMU_START|GGT_GMU_STATUS|GGT_GMU_PROBE|GGT_A750_START|GGT_A750_RING|GGT_A750_IB1|GGT_A750_ONLINE|GGT_A750_OFFLINE|GGT_A750_BLIT|GGT_A750_UABI_SMOKE|GGT_A750_COMPUTE|GGT_A750_DRAW3D|GGT_A750_TEX|GGT_A750_PRESENT|GGT_A750_PRESENT_CLEAR|GGT_A750_UC_SMOKE|GGT_A750_UC_COMPUTE,
    GGT_COMMANDS=GGT_STATUS|GGT_OBSERVE|GGT_HFI_COMMANDS|GGT_GMU_COMMANDS|GGT_STACK|GGT_SHARE|GGT_CMDDB };
enum { GGT_UNAVAILABLE, GGT_PREPARING, GGT_READY, GGT_STOPPING, GGT_STOPPED, GGT_FAILED };
struct gg_terminal_mailbox { unsigned requests, stage, mode; };
static inline int gg_terminal_equal(const char *a,const char *b)
{
    if(!a)return 0;
    while(*a && *a==*b){++a;++b;}
    return *a==*b;
}
static inline unsigned gg_terminal_command(const char *command)
{
    return gg_terminal_equal(command,"gpu.status")?GGT_STATUS:
        gg_terminal_equal(command,"gpu.observe")?GGT_OBSERVE:
        gg_terminal_equal(command,"gpu.hfi.pin")?GGT_HFI_PIN:
        gg_terminal_equal(command,"gpu.hfi.status")?GGT_HFI_STATUS:
        gg_terminal_equal(command,"gpu.hfi.query")?GGT_HFI_QUERY:
        gg_terminal_equal(command,"gpu.hfi.poll")?GGT_HFI_POLL:
        gg_terminal_equal(command,"gpu.hfi.log")?GGT_HFI_LOG:
        gg_terminal_equal(command,"gpu.gmu.load")?GGT_GMU_LOAD:
        gg_terminal_equal(command,"gpu.gmu.start")?GGT_GMU_START:
        gg_terminal_equal(command,"gpu.gmu.status")?GGT_GMU_STATUS:
        gg_terminal_equal(command,"gpu.gmu.probe")?GGT_GMU_PROBE:
        gg_terminal_equal(command,"gpu.a750.start")?GGT_A750_START:
        gg_terminal_equal(command,"gpu.a750.ring")?GGT_A750_RING:
        gg_terminal_equal(command,"gpu.a750.ib1")?GGT_A750_IB1:
        gg_terminal_equal(command,"gpu.a750.online")?GGT_A750_ONLINE:
        gg_terminal_equal(command,"gpu.a750.offline")?GGT_A750_OFFLINE:
        gg_terminal_equal(command,"gpu.a750.blit")?GGT_A750_BLIT:
        gg_terminal_equal(command,"gpu.a750.uabi_smoke")?GGT_A750_UABI_SMOKE:
        gg_terminal_equal(command,"gpu.a750.compute")?GGT_A750_COMPUTE:
        gg_terminal_equal(command,"gpu.a750.draw3d")?GGT_A750_DRAW3D:
        gg_terminal_equal(command,"gpu.a750.tex")?GGT_A750_TEX:
        gg_terminal_equal(command,"gpu.a750.present")?GGT_A750_PRESENT:
        gg_terminal_equal(command,"gpu.a750.present.clear")?GGT_A750_PRESENT_CLEAR:
        gg_terminal_equal(command,"gpu.a750.uc_smoke")?GGT_A750_UC_SMOKE:
        gg_terminal_equal(command,"gpu.a750.uc_compute")?GGT_A750_UC_COMPUTE:
        gg_terminal_equal(command,"gpu.cmddb")?GGT_CMDDB:
        gg_terminal_equal(command,"gpu.stack")?GGT_STACK:
        gg_terminal_equal(command,"gpu.share")?GGT_SHARE:0;
}
static inline int gg_terminal_open(struct gg_terminal_mailbox *m)
{
    unsigned expected=0;
    return __atomic_compare_exchange_n(&m->requests,&expected,GGT_ACTIVE,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static inline int gg_terminal_request(struct gg_terminal_mailbox *m,unsigned request)
{
    unsigned expected=__atomic_load_n(&m->requests,__ATOMIC_ACQUIRE);
    if(!request || (request&(request-1)) || (request&~(unsigned)GGT_COMMANDS))return 0;
    do {
        if(!(expected&GGT_ACTIVE))return 0;
    } while(!__atomic_compare_exchange_n(&m->requests,&expected,expected|request,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    return 1;
}
static inline unsigned gg_terminal_take(struct gg_terminal_mailbox *m)
{
    return __atomic_fetch_and(&m->requests,~(unsigned)GGT_COMMANDS,__ATOMIC_ACQ_REL)&(unsigned)GGT_COMMANDS;
}
static inline unsigned gg_terminal_close(struct gg_terminal_mailbox *m)
{
    return __atomic_exchange_n(&m->requests,GGT_CLOSING,__ATOMIC_ACQ_REL)&GGT_COMMANDS;
}
static inline void gg_terminal_finish(struct gg_terminal_mailbox *m)
{
    __atomic_store_n(&m->requests,0u,__ATOMIC_RELEASE);
}
static inline const char *gg_terminal_stage_name(unsigned stage)
{
    const char *const names[]={"unavailable","preparing","host-memory-prepared","stopping","stopped","failed"};
    return stage<sizeof(names)/sizeof(names[0])?names[stage]:"invalid";
}
#endif
