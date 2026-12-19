#include "cn.h"
static atomic_int askText;
static pthread_mutex_t hudLock=PTHREAD_MUTEX_INITIALIZER;
static void MS acquire(intptr_t obj){
 if(!active){((void(MS*)(intptr_t))(g_game+X_ONACQUIRE_ORIG))(obj);return;}
 if(*(uintptr_t*)(g_block+256)!=(uintptr_t)obj&&pthread_mutex_trylock(&hudLock)==0){consider(obj);pthread_mutex_unlock(&hudLock);}
 if(*(uint32_t*)(MENU_BASE+0x17fae0)&12)*(uint32_t*)(MENU_BASE+0x17cd7c)=0;
 ((AcqHook)(MENU_BASE+L.ours[2]))(obj);
}
static int MS waypoint(float*out){
 float a[3],b[3];if(!out||!host.memory.read(g_game+0x76cfce0,(void*)a,12)||!host.memory.read(g_game+0x76cfce0,(void*)b,12))return 0;
 if(!isfinite(a[0])||!isfinite(a[1])||fabsf(a[0])>50000||fabsf(a[1])>50000||(!a[0]&&!a[1])||memcmp(a,b,8))return 0;
 memcpy(out,a,8);return 1;
}
static void MS release_value(void*v,void*obj,uintptr_t fn){
 if(fn!=g_game+0xeaec00||!v||!obj||!readable((uintptr_t)v,40))return;
 uint32_t type=lan_word((uint8_t*)v+24);
 if(!(type&64)||*(void**)((uint8_t*)v+32)!=obj)return;
 uint64_t args[]={(uintptr_t)v,(uintptr_t)obj},ret=0;
 uint32_t sig=0;host.memory.call_win64(fn,args,2,&ret,&sig);
}
static int prepare(void){
 if(!alloc_at(CTRL_BASE,CTRL_SIZE)){LOG("control allocation failed");return 0;}
 static const char*names[]={"anims.bin","data.bin","spawn.bin","lhm.bin"};
 for(int i=0;i<4;i++)if(!(g_files[i]=read_file(names[i],&g_file_size[i])))return 0;
 if(!map_menu())return 0;
 g_block=calloc(1,0x4000);g_zeros=calloc(1,65536);if(!g_block||!g_zeros)return 0;
 memcpy(g_block,"BBSMENL2",8);
 uint8_t*page=(void*)(CTRL_BASE+0xe0000);
 #include "setup.h"
 uintptr_t*arena=(void*)(MENU_BASE+0x1b0000);
 arena[0]=0x31414e5241454cULL;arena[1]=0x140000;
 *(void**)(CTRL_BASE+0x700)=arena;
 *(void**)(CTRL_BASE+0x720)=waypoint;
 *(void**)(CTRL_BASE+0x730)=release_value;
 *(void**)(CTRL_BASE+0xf0100)=pc_camera;
 if(!cn_setup())return 0;
 if(mprotect(page,4096,PROT_READ|PROT_EXEC)||mprotect((void*)MENU_BASE,0xfa000,PROT_READ|PROT_EXEC)||
 mprotect((void*)CAVE_BASE,K7_CODE_BYTES,PROT_READ|PROT_EXEC)||mprotect((void*)g_low,LOW_SIZE,PROT_READ|PROT_WRITE|PROT_EXEC))return 0;
 LOG("K7 assets verified, arena 1280 KiB");return 1;
}
static bool keyboard(uintptr_t u,uint8_t k,bool down,uint16_t repeat,uint8_t mods){
 keys[k]=down;if(!live)return false;
 if(down)keyboardMode=1;
 if(askText){if(down&&(k==13||k==27||k==8))pressed[k]=1;
  return true;}
 if(k==115&&!keys[18]&&!(mods&PENGVIN_MOD_ALT)){if(down&&!repeat){requested=1;trigger=1;}return true;}
 if(active&&!shown&&(k==113||k==114||k==116||k==66)){if(down&&!repeat)atomic_fetch_or(&hot,k==113?2:k==114?4:k==116?8:1);return k!=66;}
 if(shown&&((k>=33&&k<=40)||k==8||k==13||k==27||k==45||k==46||k==96||k==98||k==100||k==101||k==102||k==104||k==113)){
  if(down&&!repeat)pressed[k]=1;
  return true;
 }
 return false;
}
static uint32_t gamepad(uintptr_t u,uint32_t slot,bool connected,pengvin_pad_t*p){
 if(slot||!p)return 0;
 pthread_mutex_lock(&padlock);
 if(connected){if(p->buttons)keyboardMode=0;if(live)edges|=p->buttons&~current.buttons;current=*p;}
 else {current=(pengvin_pad_t){0};edges=0;}
 pthread_mutex_unlock(&padlock);
 uint32_t chord=PENGVIN_PAD_RIGHT_THUMB|PENGVIN_PAD_DPAD_RIGHT;
 if(live&&!active&&(p->buttons&chord)==chord){requested=1;trigger=1;}
 uint32_t mask=shown?(PENGVIN_PAD_NAV_MASK|PENGVIN_PAD_X|PENGVIN_PAD_Y|PENGVIN_PAD_LEFT_SHOULDER|PENGVIN_PAD_RIGHT_SHOULDER):0;
 p->buttons&=~mask;return mask;
}
static void textinput(void){
 pengvin_input_ext_api_t*x=&host.input_ext;
 if(g_entry_open){
  if(!atomic_exchange(&askText,1))x->set_want_text(x->ctx,true);
  uint32_t chars[32];size_t n=x->drain_typed(x->ctx,chars,32);
  for(size_t i=0;i<n&&i<32;i++)if(chars[i]>=32)entry_char(&g_entry,chars[i]);
  if(atomic_exchange(&pressed[8],0))entry_char(&g_entry,8);
  if(atomic_exchange(&pressed[13],0))entry_close(1);
  if(atomic_exchange(&pressed[27],0))entry_close(2);
  if(n||!g_entry.len){char str[512];entry_utf8(g_entry.text,str,sizeof str,0);if(*str)host.toast(host.ctx,(pengvin_utf8_t){(void*)str,strlen(str)},1300);}
 }
 if(!g_entry_open&&atomic_exchange(&askText,0))x->set_want_text(x->ctx,false);
}
static void tick(uintptr_t u,uint32_t frame,double dt,bool player){
 static uint64_t last,scan;static int failed;
 live=player;
 if(!player||failed||!host.natives.on_script_thread())return;
 uint64_t now=GetTickCount64();if(now-last<14)return;last=now;
 if(!active){
  if(!requested||!*(uintptr_t*)(g_game+X_HUD_OBJECT))return;
  if(!prepare()){LOG("STOP K7 initialization");failed=1;return;}
  running=1;if(pthread_create(&worker,NULL,helper,NULL)){running=0;failed=1;LOG("STOP file service");return;}
  active=1;LOG("F4 / pad activated");
 }
 if(now-scan>=1000){
  scan=now;pthread_mutex_lock(&hudLock);
  uintptr_t list=rd(g_game+X_HUD_LIST),entries=list?rd(list+32):0;
  uint32_t count=list&&readable(list+28,4)?*(uint32_t*)(list+28):0;
  for(uint32_t i=0;entries&&i<count&&i<64;i++){uintptr_t obj=rd(rd(entries+8*i)+0x1348);if(obj)consider(obj);}
  pick_hud();pthread_mutex_unlock(&hudLock);
 }
 textinput();refresh_pools();refresh_catalog();k7_keys();
 uint8_t p[128]={0};
 if(!g_ticks)LOG("first pad tick");
 ((PadHook)(MENU_BASE+L.ours[0]))(1,p);
 if(!g_ticks)LOG("first script tick");
 g_entry_stub();g_ticks++;
 int open=*(uint32_t*)(MENU_BASE+L.open)!=0;
 if(g_ticks==1||open!=shown)LOG("frame=%llu open=%d HUD=%d",(unsigned long long)g_ticks,open,!!*(uintptr_t*)(g_block+256));
 shown=open;
 static int opened;if(open)opened=1;
 if(!opened&&g_ticks<100&&g_ticks%15==0)trigger=1;
}
static void stop(uintptr_t u){
 active=0;live=0;if(atomic_exchange(&running,0))pthread_join(worker,NULL);LOG("shutdown");
}
static bool slot(uintptr_t off,uintptr_t orig,void*fn){
 uintptr_t val=g_game+orig;
 return host.hooks.stage_patch(host.hooks.ctx,g_game+off,(void*)&val,(void*)&fn,8);
}
__attribute__((visibility("default"))) bool pengvin_mod_entry(const pengvin_host_api_t*h,pengvin_mod_callbacks_t*c){
 if(!h||!c||h->abi_version!=1||h->size<sizeof *h||!h->mod_dir.len||h->mod_dir.len>180||!h->title_base||h->title_image_size<0xabc0000)return false;
 host=*h;g_game=h->title_base;memcpy(g_dir,h->mod_dir.data,h->mod_dir.len);
 strcpy(fs_root,g_dir);fs_mkdirs();snprintf(g_log_path,sizeof g_log_path,"%s/leonidaCN.log",fs_root);
 FILE*f=fopen(g_log_path,"w");if(f)fclose(f);
 static const uint32_t check[]={0x4b40,0x4d9dab0,0x2370e70,0x2370eb0,0x2371e60,0x1cd5210};
 static const uint64_t expected[]={0x5355575656415741,0x2a751049ff018b48,0xc957f0c528ec8348,0xc50d390874fff983,0xd3928ec83485756,0x854808e70cbe058b};
 for(int i=0;i<6;i++){
   uint64_t head=0;
   if(!host.memory.read(g_game+check[i],(void*)&head,8)||head!=expected[i]){
    LOG("STOP title mismatch at %x",check[i]);return false;
   }
 }
 if(!slot(X_ONACQUIRE_SLOT,X_ONACQUIRE_ORIG,acquire)||!slot(X_IMAGE_SLOT,X_IMAGE_ORIG,pc_image)){LOG("STOP HUD slot conflict or game version mismatch");return false;}
 c->size=sizeof *c;c->tick=tick;c->on_key=keyboard;c->on_gamepad=gamepad;c->shutdown=stop;
 reserve_k7();
 LOG("leonidaCN K7 PengVIn standby. F4 in free roam.");return true;
}
