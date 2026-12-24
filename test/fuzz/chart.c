#include "chart.h"
#include "songconv.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
void plat_log(const char*f,...){(void)f;} 
static char dir[200];
static void put(const char*n,const void*d,size_t l){char p[300];snprintf(p,300,"%s/%s",dir,n);FILE*f=fopen(p,"wb");if(f){fwrite(d,1,l,f);fclose(f);}}
int LLVMFuzzerTestOneInput(const uint8_t * d, size_t n)
{
    if (!dir[0]) { snprintf(dir,200,"/dev/shm/ghvfz_%d",getpid()); mkdir(dir,0700); }
    if (n < 2) return 0;
    char p[300], out[400], err[200]; int k = d[0] % 3; d++, n--;
    snprintf(p,300,"%s/notes.chart",dir); unlink(p); snprintf(p,300,"%s/notes.mid",dir); unlink(p); snprintf(p,300,"%s/notes.vhc",dir); unlink(p); snprintf(p,300,"%s/ghvita.ini",dir); unlink(p);
    if (k < 2) {
        put("song.ini","[song]\nname=a\nartist=b\n",24); put(k?"notes.mid":"notes.chart",d,n);
        ConvOptions o = {0}; o.in_place = true;
        songconv_install(dir,dir,&o,out,sizeof out,err,sizeof err);
    } else put("notes.vhc",d,n);
    snprintf(p,300,"%s/notes.vhc",dir);
    Chart * c = chart_load(p);
    if (c) { for (int a=0;a<PART_COUNT;a++) for (int b=0;b<DIFF_COUNT;b++) { const Part*q=chart_part(c,a,b); if(q){volatile uint32_t s=0; for(int i=0;i<q->note_count;i++) s+=q->notes[i].len;} } chart_quarters(c,12.5); chart_free(c); }
    return 0;
}
