#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/gpu/giulia_gpu_terminal.h"

struct race {
    struct gg_terminal_mailbox mailbox;
    unsigned go;
    int accepted;
};
static void *requester(void *cookie)
{
    struct race *r=(struct race *)cookie;
    while(!__atomic_load_n(&r->go,__ATOMIC_ACQUIRE)) {}
    r->accepted=gg_terminal_request(&r->mailbox,GGT_OBSERVE);
    return NULL;
}
int main(void)
{
    struct gg_terminal_mailbox m={0};
    const char *bad[]={"gpu.status ","gpu.observe now","gpu.status\nping","gpu.observe;ping","gpu","gpu.start","GPU.status","gpu.cmddb now","gpu.cmddb;ping","gpu.gmu.probe now","gpu.gmu.probe\nping","gpu.a750.start now","gpu.a750.start;ping","gpu.a750.ring now","gpu.a750.ring;ping","gpu.a750.ib1 now","gpu.a750.ib1;ping","gpu.a750.online now","gpu.a750.online;ping","gpu.a750.offline now","gpu.a750.offline;ping","gpu.a750.blit now","gpu.a750.blit;ping","gpu.a750.uabi_smoke now","gpu.a750.uabi_smoke;ping","gpu.a750.compute now","gpu.a750.compute;ping","gpu.a750.draw3d now","gpu.a750.draw3d;ping","gpu.a750.tex now","gpu.a750.tex;ping","gpu.a750.present now","gpu.a750.present;ping","gpu.a750.present.clear now","gpu.a750.present.clear;ping","gpu.a750.uc_smoke now","gpu.a750.uc_smoke;ping","gpu.a750.uc_compute now","gpu.a750.uc_compute;ping","",NULL};
    unsigned i;
    assert(gg_terminal_command("gpu.status")==GGT_STATUS);
    assert(gg_terminal_command("gpu.observe")==GGT_OBSERVE);
    assert(gg_terminal_command("gpu.cmddb")==GGT_CMDDB);
    assert(gg_terminal_command("gpu.gmu.probe")==GGT_GMU_PROBE);
    assert(gg_terminal_command("gpu.a750.start")==GGT_A750_START);
    assert(gg_terminal_command("gpu.a750.ring")==GGT_A750_RING);
    assert(gg_terminal_command("gpu.a750.ib1")==GGT_A750_IB1);
    assert(gg_terminal_command("gpu.a750.online")==GGT_A750_ONLINE);
    assert(gg_terminal_command("gpu.a750.offline")==GGT_A750_OFFLINE);
    assert(gg_terminal_command("gpu.a750.blit")==GGT_A750_BLIT);
    assert(gg_terminal_command("gpu.a750.uabi_smoke")==GGT_A750_UABI_SMOKE);
    assert(gg_terminal_command("gpu.a750.compute")==GGT_A750_COMPUTE);
    assert(gg_terminal_command("gpu.a750.draw3d")==GGT_A750_DRAW3D);
    assert(gg_terminal_command("gpu.a750.tex")==GGT_A750_TEX);
    assert(gg_terminal_command("gpu.a750.present")==GGT_A750_PRESENT);
    assert(gg_terminal_command("gpu.a750.present.clear")==GGT_A750_PRESENT_CLEAR);
    assert(gg_terminal_command("gpu.a750.uc_smoke")==GGT_A750_UC_SMOKE);
    assert(gg_terminal_command("gpu.a750.uc_compute")==GGT_A750_UC_COMPUTE);
    assert((GGT_HFI_COMMANDS & (GGT_CMDDB | GGT_GMU_PROBE | GGT_A750_START | GGT_A750_RING | GGT_A750_IB1 | GGT_A750_ONLINE | GGT_A750_OFFLINE | GGT_A750_BLIT | GGT_A750_UABI_SMOKE | GGT_A750_COMPUTE | GGT_A750_DRAW3D | GGT_A750_TEX | GGT_A750_PRESENT | GGT_A750_PRESENT_CLEAR | GGT_A750_UC_SMOKE | GGT_A750_UC_COMPUTE | GGT_STACK | GGT_SHARE)) == 0);
    for(i=0;i<sizeof(bad)/sizeof(bad[0]);++i)assert(!gg_terminal_command(bad[i]));
    assert(!gg_terminal_request(&m,GGT_STATUS));
    assert(gg_terminal_open(&m));assert(!gg_terminal_open(&m));
    assert(!gg_terminal_request(&m,GGT_STATUS|GGT_OBSERVE));
    assert(!gg_terminal_request(&m,GGT_CMDDB|GGT_GMU_PROBE));
    assert(!gg_terminal_request(&m,GGT_ACTIVE));
    for(i=0;i<1000;++i)assert(gg_terminal_request(&m,GGT_STATUS));
    assert(gg_terminal_request(&m,GGT_OBSERVE));
    assert(gg_terminal_request(&m,GGT_CMDDB));
    assert(gg_terminal_request(&m,GGT_GMU_PROBE));
    assert(gg_terminal_request(&m,GGT_A750_START));
    assert(gg_terminal_request(&m,GGT_A750_RING));
    assert(gg_terminal_request(&m,GGT_A750_IB1));
    assert(gg_terminal_request(&m,GGT_A750_ONLINE));
    assert(gg_terminal_request(&m,GGT_A750_OFFLINE));
    assert(gg_terminal_request(&m,GGT_A750_BLIT));
    assert(gg_terminal_request(&m,GGT_A750_UABI_SMOKE));
    assert(gg_terminal_request(&m,GGT_A750_COMPUTE));
    assert(gg_terminal_request(&m,GGT_A750_DRAW3D));
    assert(gg_terminal_request(&m,GGT_A750_TEX));
    assert(gg_terminal_request(&m,GGT_A750_PRESENT));
    assert(gg_terminal_request(&m,GGT_A750_PRESENT_CLEAR));
    assert(gg_terminal_request(&m,GGT_A750_UC_SMOKE));
    assert(gg_terminal_request(&m,GGT_A750_UC_COMPUTE));
    assert(gg_terminal_take(&m)==(GGT_STATUS|GGT_OBSERVE|GGT_CMDDB|GGT_GMU_PROBE|GGT_A750_START|GGT_A750_RING|GGT_A750_IB1|GGT_A750_ONLINE|GGT_A750_OFFLINE|GGT_A750_BLIT|GGT_A750_UABI_SMOKE|GGT_A750_COMPUTE|GGT_A750_DRAW3D|GGT_A750_TEX|GGT_A750_PRESENT|GGT_A750_PRESENT_CLEAR|GGT_A750_UC_SMOKE|GGT_A750_UC_COMPUTE));
    assert(!gg_terminal_take(&m));
    assert(gg_terminal_request(&m,GGT_STATUS));
    assert(gg_terminal_close(&m)==GGT_STATUS);
    assert(!gg_terminal_request(&m,GGT_OBSERVE));
    assert(!gg_terminal_open(&m)); /* Joining owner still excludes a new one. */
    gg_terminal_finish(&m);assert(gg_terminal_open(&m));
    assert(!gg_terminal_close(&m));gg_terminal_finish(&m);
    for(i=0;i<2000;++i) {
        struct race r={{0},0,0};pthread_t thread;
        assert(gg_terminal_open(&r.mailbox));
        assert(!pthread_create(&thread,NULL,requester,&r));
        __atomic_store_n(&r.go,1u,__ATOMIC_RELEASE);
        unsigned cancelled=gg_terminal_close(&r.mailbox);
        assert(!pthread_join(thread,NULL));
        /* Every accepted request survives in the closed owner's cancellation
         * batch; a request racing after close cannot enter a later owner. */
        assert(!!(cancelled&GGT_OBSERVE)==r.accepted);
        assert(!gg_terminal_request(&r.mailbox,GGT_STATUS));
        assert(!gg_terminal_open(&r.mailbox));
        gg_terminal_finish(&r.mailbox);assert(gg_terminal_open(&r.mailbox));
        assert(!gg_terminal_take(&r.mailbox));
        gg_terminal_close(&r.mailbox);gg_terminal_finish(&r.mailbox);
    }
    assert(!strcmp(gg_terminal_stage_name(GGT_READY),"host-memory-prepared"));
    assert(!strcmp(gg_terminal_stage_name(GGT_FAILED),"failed"));
    assert(!strcmp(gg_terminal_stage_name(100),"invalid"));
    puts("GPU terminal exact commands, coalescing, ownership epochs and 2000 close/request races passed");
    return 0;
}
