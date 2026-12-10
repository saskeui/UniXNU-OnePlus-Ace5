#include <stdint.h>
#include <assert.h>
#define VERMEER_HOST_TEST 1
uint64_t gPhysBase=0x880000000ULL, gPhysSize=0x80000000ULL;
#include "vermeer_ufs_dma.h"
#include "vermeer_usb_protocol.h"
#include "vermeer_media_policy.h"
int main(void) {
 assert(vu_dma_allowed(gPhysBase,1,0x01000000,0x5111));
 assert(!vu_dma_allowed(gPhysBase,0,0x01000000,0x5111));
 assert(!vu_dma_allowed(gPhysBase,1,0,0x5111));
 assert(!vu_dma_allowed(gPhysBase-0x4000,1,0x01000000,0x5111));
 assert(!vu_dma_allowed(gPhysBase+gPhysSize-0x4000,1,0x01000000,0x5111));
 assert(vusb_dma_allowed(gPhysBase,0x4000,36));
 assert(vusb_dma_allowed(gPhysBase,0x8000,36));
 assert(!vusb_dma_allowed(gPhysBase,0x2000,36));
 assert(!vusb_dma_allowed(gPhysBase,0x6000,36));
 assert(!vusb_dma_allowed(gPhysBase,0x10000,36));
 assert(!vusb_dma_allowed(gPhysBase,0x4000,32));
 assert(!vusb_dma_allowed(gPhysBase+gPhysSize,0x4000,36));
 assert(!vusb_dma_allowed(gPhysBase+gPhysSize-0x4000,0x8000,36));
 assert(!vusb_dma_allowed(gPhysBase+1,0x4000,36));
 assert(!vusb_dma_allowed(UINT64_MAX-0x3fff,0x4000,64));
 assert(!vusb_dma_allowed(UINT64_MAX-0x7fff,0x8000,64));
#if VI_FIRST == 52931584ULL
 assert(VI_PART_BLOCKS==8388608ULL);
 assert(vi_write_allowed(1,52931584ULL,8388608ULL,52931584ULL,2));
 assert(!vi_write_allowed(1,3920350ULL,57400861ULL,3920350ULL,2));
 assert(!vi_write_allowed(1,3920350ULL,49011234ULL,3920350ULL,2));
 assert(!vi_write_allowed(1,52931584ULL,8388608ULL,52931583ULL,1));
 assert(!vi_write_allowed(1,2570304ULL,59272123ULL,2570304ULL,2));
 assert(VU_DMA_SIZE==0x24000U);
 assert(vi_write_allowed(1,52931584ULL,8388608ULL,52931584ULL,32));
 assert(!vi_write_allowed(1,52931584ULL,8388608ULL,52931584ULL,33));
 assert(!vi_write_allowed(1,52931584ULL,8388608ULL,52931584ULL+4194304ULL-1,2));
#else
 assert(vi_write_allowed(1,3920350,57400861,3920350,2));
 assert(!vi_write_allowed(1,2570304,59272123,2570304,2));
 assert(VU_DMA_SIZE==0x24000U);
 assert(vi_write_allowed(1,3920350,57400861,3920350,32));
 assert(!vi_write_allowed(1,3920350,57400861,3920350,33));
 assert(!vi_write_allowed(1,3920350,57400861,3920350+4194304-1,2));
#endif
 assert(!vu_dma_allowed(gPhysBase+gPhysSize-0x20000,1,0x01000000,0x5111));
 gPhysSize=1;
 assert(!vusb_dma_allowed(gPhysBase,0x4000,36));
 assert(!vu_dma_allowed(gPhysBase,1,0x01000000,0x5111));
 return 0;
}
