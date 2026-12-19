#define _GNU_SOURCE
#include "pengvin_mod.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <pthread.h>
#include <time.h>
#include <string.h>
#include <math.h>
#include <openssl/sha.h>
#define MS __attribute__((ms_abi))
#define MAX_PATH 4096
typedef int32_t LONG;
typedef pthread_mutex_t CRITICAL_SECTION;
#define InitializeCriticalSection(m) pthread_mutex_init(m,NULL)
#define EnterCriticalSection pthread_mutex_lock
#define LeaveCriticalSection pthread_mutex_unlock
#define InterlockedExchange(p,v) __atomic_exchange_n(p,v,__ATOMIC_SEQ_CST)
#define MemoryBarrier() atomic_thread_fence(memory_order_seq_cst)
#define _mkdir(p) mkdir(p,0755)
static pengvin_host_api_t host;
static atomic_int active,running,requested,shown,live,trigger;
static pthread_t worker;
static uint64_t GetTickCount64(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static size_t span_at(uintptr_t p){
 FILE*f=fopen("/proc/self/maps","r");if(!f)return 0;
 char line[512],mode[5];uintptr_t a,b;size_t n=0;
 while(fgets(line,sizeof line,f))if(sscanf(line,"%lx-%lx %4s",&a,&b,mode)==3&&p>=a&&p<b){if(*mode=='r')n=b-p;break;}
 fclose(f);return n;
}
static void*alloc_at(uintptr_t a,size_t n){
 void*p=mmap((void*)a,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
 if(p==MAP_FAILED)return NULL;
 if((uintptr_t)p!=a){munmap(p,n);return NULL;}return p;
}
