#include "k7.c"
#include <assert.h>
#include <signal.h>
#include <ucontext.h>
#include <sys/wait.h>
static void step(int sig,siginfo_t*info,void*ctx){
 uintptr_t ip=((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
 if(sig==SIGSEGV){_exit(77);}
 if(ip==CAVE_BASE+0x877a)return;
 if(ip!=CAVE_BASE+0x8781)_exit(2);
 _exit(*(volatile unsigned char*)(CAVE_BASE+0xb130)==1?0:3);
}
static void replay(void){
 pid_t p=fork();assert(p>=0);
 if(!p){
  struct sigaction sa={.sa_sigaction=step,.sa_flags=SA_SIGINFO};
  sigaction(SIGTRAP,&sa,NULL);sigaction(SIGSEGV,&sa,NULL);
  uintptr_t pc=CAVE_BASE+0x877a;
  asm volatile("pushfq; orq $0x100,(%%rsp); popfq; jmp *%0"::"r"(pc):"memory");
  _exit(5);
 }
 int status;assert(waitpid(p,&status,0)==p);
 printf("F4 write replay exit=%d\n",WEXITSTATUS(status));
 assert(WIFEXITED(status)&&WEXITSTATUS(status)==0);
}
static bool nodown(uint8_t k){return false;}
static bool yes(void){return true;}
static bool testslot(uintptr_t c,uintptr_t addr,const uint8_t*o,const uint8_t*n,size_t z){return z==8;}
static bool read8(uintptr_t at,uint8_t*out,size_t n){
 static const uint64_t expected[]={0x5355575656415741,0x2a751049ff018b48,0xc957f0c528ec8348,0xc50d390874fff983,0xd3928ec83485756,0x854808e70cbe058b};
 static unsigned i;assert(n==8&&i<6);memcpy(out,&expected[i++],8);return true;
}
int main(int argc,char**argv){
if(argc>2)assert(alloc_at(0x10000,0xffff0000ULL));
 pengvin_host_api_t h={.abi_version=1,.size=sizeof h,.title_image_size=0xb000000,.title_base=0x140000000,.mod_dir={(void*)argv[1],strlen(argv[1])},.memory.read=read8,.hooks.stage_patch=testslot,.input.is_key_down=nodown,.natives.on_script_thread=yes};
 pengvin_mod_callbacks_t c={0};assert(pengvin_mod_entry(&h,&c));
 assert(prepare());assert(L.entry==0x35f&&L.open==0x17f9b8);
char cn[256];assert(!strcmp(localize("<font>Player</font>",cn,sizeof cn),"<font>玩家</font>"));
 if(argc>2){
  uint64_t ptr;memcpy(&ptr,(void*)(WIDE_BASE+16*2485+2),8);
  printf("full target %lx\n",ptr);assert(ptr==g_low+0x21b0);
  assert(!memcmp((void*)(WIDE_BASE+16*2486+2),&ptr,8));
 }
replay();
 uint8_t*buf=(void*)(MENU_BASE+0x1b1000);memcpy(buf,"LAG1",4);
 Mailbox r={.op=5,.ptr=(uintptr_t)buf,.cap=131072};uint32_t n;
 assert(!serve_files(&r,&r,&n));printf("Language %u %u\n",lan_word(buf),n);
 assert(lan_word(buf)==4413);
 live=1;assert(c.on_key(0,115,1,0,0));c.on_key(0,115,0,0,0);assert(requested&&trigger);
 uint8_t test[128];pc_pad_read(1,test);printf("F4 mask=%x\n",lan_word(test));assert(lan_word(test));
 *(uint32_t*)(MENU_BASE+L.open)=shown=1;
 int codes[]={104,98,100,102,101,96};int expect[]={16,64,128,32,16384,8192};
 for(int i=0;i<6;i++){assert(c.on_key(0,codes[i],1,0,0));c.on_key(0,codes[i],0,0,0);pc_pad_read(1,test);assert(lan_word(test)==expect[i]);}
 assert(!c.on_key(0,122,1,0,0));
 assert(!c.on_key(0,115,true,0,PENGVIN_MOD_ALT));
 uint8_t *tmp=(void*)(MENU_BASE+0x186a18);memset(tmp,0,6416);memcpy(tmp,"LAG1FAV1",8);tmp[8]=1;tmp[16]=7;
 uint32_t sum=2166136261u;for(int i=8;i<48;i++)if(i<12||i>=16)sum=(sum^tmp[i])*16777619u;
 memcpy(tmp+12,&sum,4);r=(Mailbox){.op=18,.cap=6416,.len=48,.ptr=(uintptr_t)tmp};
 assert(!serve_files(&r,&r,&n)&&n==48);r.op=17;tmp[16]=0;assert(!serve_files(&r,&r,&n)&&tmp[16]==7);
 r.op=18;tmp[16]=6;assert(serve_files(&r,&r,&n)<0);
 puts("favorites verified");
 shown=0;active=1;
 *(uint32_t*)(MENU_BASE+0x17cc68)=1;
 for(int k=113;k<=114;k++){c.on_key(0,k,true,0,0);k7_keys();assert(*(uint32_t*)(MENU_BASE+(k==113?0x18cb10:0x191b90))==1);}
 volatile RangeRequest*box=(void*)(g_zeros+0xfc78);
 *box=(RangeRequest){.magic=0x314e4148,.op=3,.seq=2,.dest=(uintptr_t)buf,.length=64,.source=0};
 running=1;assert(!pthread_create(&worker,NULL,helper,NULL));for(int i=0;i<100&&box->ack!=2;i++)usleep(2000);
 assert(box->ack==2&&!memcmp(buf,"LAN1",4));c.shutdown(0);assert(!running);
 puts("K7 PASS");
}
