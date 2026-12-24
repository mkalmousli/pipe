// A core that is valid and crashes after 20 frames: the next start must go back to the one before.
#include "../../abi/pipe_abi.h"
#include <stdlib.h>
static int n;
static int st(char*e,size_t l){(void)e;(void)l;return 0;} static void*cr(PipeHost*h){(void)h;return calloc(1,8);}
static int pr(void*s,const PipeHandoff*p,uint64_t b){(void)s;(void)p;(void)b;return 1;} static void ad(void*s,const PipeHandoff*f){(void)s;(void)f;}
static uint64_t fr(void*s,const PipeFrame*f){(void)s;(void)f;if(++n>20)abort();return 0;}
static void sn(void*s,PipeHandoff*o){(void)s;o->state="{}";o->state_len=2;} static int re(void*s){(void)s;return 1;} static void de(void*s){free(s);}
static const PipeCore K={sizeof K,PIPE_ABI,1900000000,"bad",st,cr,pr,ad,fr,sn,sn,re,de};
PIPE_EXPORT const PipeCore*pipe_core_entry(uint32_t a){return a?&K:0;}
