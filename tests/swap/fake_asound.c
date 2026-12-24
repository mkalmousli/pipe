// Stand-in sound card: plays in real time into $FAKE_PCM; when it runs dry it notes the time and the gap.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static FILE *f,*lg; static double start; static long long written; static int on, dry;
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static long queued(void){ if(!on) return 0; return (long)(written-(long long)((now()-start)*48000)); }
int snd_pcm_open(void**p,const char*n,int s,int m){(void)n;(void)s;(void)m;*p=&f;f=fopen(getenv("FAKE_PCM"),"wb");lg=fopen(getenv("FAKE_LOG"),"w");setvbuf(lg,0,_IOLBF,0);return 0;}
int snd_pcm_close(void*p){(void)p;if(f)fclose(f);f=0;fprintf(lg,"close dry=%d\n",dry);return 0;}
int snd_pcm_set_params(void*p,...){(void)p;return 0;}
long snd_pcm_avail_update(void*p){(void)p;long q=queued();if(on&&q<0){dry++;fprintf(lg,"%.3f DRY by %ld frames\n",now(),-q);on=0;return -EPIPE;}return 3840-q;}
int snd_pcm_delay(void*p,long*d){(void)p;long q=queued();*d=q>0?q:0;return 0;}
int snd_pcm_drop(void*p){(void)p;fprintf(lg,"%.3f drop\n",now());on=0;return 0;} int snd_pcm_prepare(void*p){(void)p;return 0;} int snd_pcm_pause(void*p,int e){(void)p;(void)e;return -1;}
long snd_pcm_writei(void*p,const void*b,unsigned long n){(void)p;if(!on){on=1;start=now();written=0;fprintf(lg,"%.3f start\n",now());}written+=n;fwrite(b,8,n,f);return n;}
