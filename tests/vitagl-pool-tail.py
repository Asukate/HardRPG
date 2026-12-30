#!/usr/bin/env python3
"""Exercise vitaGL's deferred main-memory region being given back to the kernel.

The real ram_ext_* functions, ram_alloc, vglReleaseRamPoolTail and vgl_free run on a
fake kernel. A live allocation must keep the region, an empty one must go back whole,
and releases racing with allocations and frees must never hand out memory that is gone.
Pass the pinned, patched vitaGL source tree used by the dependency build.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

mem = (Path(sys.argv[1]) / 'source/utils/mem_utils.c').read_text()

def function(text, signature):
    start = text.index(signature)
    brace = text.index('{', start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]

# From the #ifndef that opens the section, so its #endif stays matched.
start = mem.rindex('#ifndef HAVE_CUSTOM_HEAP', 0, mem.index('/* Deferred tail of the main-memory pool'))
end = mem.index('#ifdef HAVE_WRAPPED_ALLOCATORS', start)
region = mem[start:end]
free = function(mem, 'void vgl_free(')
s = mem.index('size_t vgl_mem_get_free_space(')
space = mem[s:mem.index('/* The same figure from a full walk', s)]
total = function(mem, 'size_t vgl_mem_get_total_space(')

preamble = r'''
#include <assert.h>
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef int GLboolean, SceUID, SceKernelMemBlockType; typedef unsigned SceSize;
#define GL_TRUE 1
#define GL_FALSE 0
#define VGL_ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define SCE_GXM_MEMORY_ATTRIB_RW 3
typedef enum {VGL_MEM_VRAM,VGL_MEM_RAM,VGL_MEM_SLOW,VGL_MEM_BUDGET,VGL_MEM_EXTERNAL,VGL_MEM_ALL} vglMemType;
typedef struct { size_t capacity, current_in_use; } SceClibMspaceStats;
/* Fake kernel: one tail block at a time. */
static char *block; static int mapped, blocks, thread_done, starts;
int sceKernelAllocMemBlock(const char*n,int t,size_t s,void*o){block=malloc(s);++blocks;return 7;}
int sceKernelGetMemBlockBase(int u,void**p){*p=block;return 0;}
int sceKernelFreeMemBlock(int u){assert(u==7&&!mapped);memset(block,0xdd,1<<20);free(block);block=0;--blocks;return 0;}
int sceGxmMapMemory(void*p,size_t s,int a){++mapped;return 0;}
int sceGxmUnmapMemory(void*p){assert(p==block);--mapped;return 0;}
int sceKernelExitThread(int r){return r;}
int sceKernelWaitThreadEnd(int t,void*a,void*b){return 0;}
int sceKernelDeleteThread(int t){return 0;}
int sceKernelDelayThread(int us){usleep(us);return 0;}
/* Bump heaps: header {size}, memory reused once a heap is empty. */
typedef struct { char *base; size_t size, at; int live; pthread_mutex_t m; } Space;
static Space spaces[2];
void *sceClibMspaceCreate(void*p,size_t s){Space*x=&spaces[1];x->base=p;x->size=s;x->at=0;x->live=0;return x;}
void sceClibMspaceDestroy(void*m){assert(!((Space*)m)->live);((Space*)m)->base=0;}
void *sceClibMspaceMalloc(void*m,size_t n){Space*x=m;void*r=0;pthread_mutex_lock(&x->m);assert(x->base);
 n=(n+31)&~15ul;if(x->at+n<=x->size){r=x->base+x->at+16;*(size_t*)(x->base+x->at)=n-16;x->at+=n;++x->live;}pthread_mutex_unlock(&x->m);return r;}
void *sceClibMspaceMemalign(void*m,size_t a,size_t n){return sceClibMspaceMalloc(m,n);}
void *sceClibMspaceCalloc(void*m,size_t a,size_t n){void*r=sceClibMspaceMalloc(m,a*n);if(r)memset(r,0,a*n);return r;}
void sceClibMspaceFree(void*m,void*p){Space*x=m;pthread_mutex_lock(&x->m);assert(x->base&&(char*)p>x->base&&(char*)p<x->base+x->size);
 if(!--x->live)x->at=0;pthread_mutex_unlock(&x->m);}
size_t sceClibMspaceMallocUsableSize(void*p){return ((size_t*)p)[-2];}
void sceClibMspaceMallocStats(void*m,SceClibMspaceStats*s){s->capacity=((Space*)m)->size;s->current_in_use=0;}
static void *mempool_mspace[VGL_MEM_ALL]; static size_t mempool_size[VGL_MEM_ALL];
static void *mempool_addr[VGL_MEM_ALL];
int (*mkxp_free_texture_pixels)(void*)=0;
static vglMemType vgl_mem_get_type_by_addr(void*p){return VGL_MEM_RAM;}
'''
checks = r'''
enum { EAGER = 1 << 20, TAIL = 4 << 20 };
static void reset(int state){
 static char eager[EAGER];
 spaces[0].base=eager;spaces[0].size=EAGER;spaces[0].at=0;spaces[0].live=0;
 pthread_mutex_init(&spaces[0].m,0);pthread_mutex_init(&spaces[1].m,0);
 mempool_mspace[VGL_MEM_RAM]=&spaces[0];mempool_size[VGL_MEM_RAM]=EAGER;
 mspace_baseline(&spaces[0],&mspace_capacity[VGL_MEM_RAM],&mspace_used[VGL_MEM_RAM]);
 ram_ext_size=TAIL;ram_ext_state=RAM_EXT_PENDING;ram_ext_live=0;
 if(state==RAM_EXT_READY)ram_ext_alloc_thread(0,0);
}
static volatile int stop; static int released;
static void *releaser(void*a){while(!stop){if(vglReleaseRamPoolTail()){++released;break;}usleep(1);}return 0;}
static void *worker(void*a){
 unsigned seed=(unsigned)(size_t)a; void *held[8]={0};
 for(int i=0;i<4000;++i){int k=rand_r(&seed)%8;
  if(held[k]){unsigned char*p=held[k];for(int j=0;j<64;++j)assert(p[j]==(unsigned char)(k+1));vgl_free(p);held[k]=0;}
  else{size_t n=(100+rand_r(&seed)%200)<<10;if((held[k]=ram_alloc(16,n,0)))memset(held[k],k+1,n);}
  if(i==2000)for(k=0;k<8;++k){if(held[k])vgl_free(held[k]);held[k]=0;}}
 for(int k=0;k<8;++k)if(held[k])vgl_free(held[k]);
 return 0;}
int main(){
 /* Still being allocated: nothing to give back, and it stays usable. */
 reset(RAM_EXT_PENDING); assert(!vglReleaseRamPoolTail() && ram_ext_state==RAM_EXT_PENDING);
 /* Ready but never used. */
 reset(RAM_EXT_READY); assert(vgl_mem_get_free_space(VGL_MEM_RAM)==EAGER+TAIL);
 assert(vglReleaseRamPoolTail()==TAIL && !blocks && !mapped);
 assert(vgl_mem_get_free_space(VGL_MEM_RAM)==EAGER && vgl_mem_get_total_space(VGL_MEM_RAM)==EAGER);
 assert(!vglReleaseRamPoolTail());
 void *p=ram_alloc(16,1<<19,0); assert(p && !ram_alloc(16,1<<20,0)); vgl_free(p);
 /* A live allocation keeps it; the last free lets it go. */
 reset(RAM_EXT_READY); p=ram_alloc(16,2<<20,0); assert(p && ram_ext_contains(p));
 void *q=ram_alloc(0,1<<20,1); assert(q && ram_ext_contains(q));
 assert(!vglReleaseRamPoolTail()); vgl_free(p); assert(!vglReleaseRamPoolTail()); vgl_free(q);
 assert(vglReleaseRamPoolTail()==TAIL && !blocks && !mapped && !ram_ext_contains(q));
 /* Racing with allocation and free on other threads. */
 for(int round=0;round<40;++round){
  reset(RAM_EXT_READY); stop=0; pthread_t t[4];
  pthread_create(&t[3],0,releaser,0);
  for(size_t i=0;i<3;++i)pthread_create(&t[i],0,worker,(void*)(i+1+round*3));
  for(int i=0;i<3;++i)pthread_join(t[i],0);
  stop=1; pthread_join(t[3],0);
  assert(!ram_ext_live);
  if(ram_ext_state!=RAM_EXT_RELEASED)assert(vglReleaseRamPoolTail()==TAIL);
  assert(!blocks && !mapped && !spaces[0].live);
 }
 printf("vitaGL pool tail: release rules and 40 racing rounds passed (%d released mid-run)\n",released);
}
'''
with tempfile.TemporaryDirectory(prefix='hardrpg-pool-tail-') as name:
    src = Path(name) / 'tail.c'
    src.write_text(preamble + region + '\n' + space + '\n' + total + '\n' + free + checks)
    exe = Path(name) / 'tail'
    subprocess.run(['cc', '-std=gnu11', '-g', '-O1', '-w', '-fsanitize=address,undefined', str(src), '-o', str(exe), '-lpthread'], check=True)
    subprocess.run([str(exe)], check=True, timeout=120)
