#include "c3_tpms_simulator/packets.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>
static void hex(const uint8_t *b, size_t n) {
    for (size_t i=0;i<n;++i) printf("%02x",b[i]);
    puts("");
}
int main() {
    uint8_t b[24], mac[]={0xf6,0xe5,0xd4,0xc3,0xb2,0xa1};
    demo::Wheels real={{24,25,25,25},{35,34,36,37}};
    demo::thaco(b,real,false,demo::NORMAL);
    assert(b[8]==0xa0); // independently captured real THACO frame
    demo::thaco(b,real,true,demo::NORMAL);
    assert(b[8]==0x86); // independently captured real temperature frame
    assert(demo::icar(b,real,4)==0);
    demo::icar(b,demo::readings(demo::NORMAL),0);
    assert(b[0]==0xfc && b[1]==8 && b[2]==1 && b[7]==30 && b[9]==0xe3);
    for (int s=0;s<3;++s) {
        auto scenario=static_cast<demo::Scenario>(s);
        auto w=demo::readings(scenario);
        printf("CASE %d\n",s);
        for (int t=0;t<2;++t) { printf("F "); hex(b,demo::thaco(b,w,t,scenario)); }
        for (unsigned i=0;i<4;++i) { printf("C "); hex(b,demo::icar(b,w,i)); }
        printf("B a1b2c3d4e5f6 -50 02010619ff");
        hex(b,demo::mai(b,w,mac,scenario));
    }
    return 0;
}
