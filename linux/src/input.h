static atomic_uchar keys[256],pressed[256];
static int key(int k){return keys[k]||host.input.is_key_down(k);}
static int tapped(int k){return atomic_exchange(&pressed[k],0)||key(k);}
static pthread_mutex_t padlock=PTHREAD_MUTEX_INITIALIZER;
static pengvin_pad_t current;
static uint32_t edges;
static int pc_pad_read(int handle,uint8_t*pad){
 static const uint32_t masks[]={8,0,0x4000,0x2000,0x8000,0x1000,16,64,128,32,1024,2048,2,4};
 pthread_mutex_lock(&padlock);pengvin_pad_t a=current;a.buttons|=edges;edges=0;pthread_mutex_unlock(&padlock);
 uint32_t b=0;for(int i=0;i<14;i++)if(a.buttons&(1u<<i))b|=masks[i];
 if(a.left_trigger>.12)b|=256;
 if(a.right_trigger>.12)b|=512;
 if(g_entry_quiet&&!key(13)&&!key(27)&&!key(8))g_entry_quiet=0;
 if(!g_entry_quiet&&*(volatile int*)(g_low+ENTRY_STATUS)){
  if(atomic_exchange(&trigger,0)||(key(115)&&!key(18))){
   uint32_t(*combo)(int)=(void*)(MENU_BASE+0xc9a70);b|=combo(0)|combo(1);
  }else if(*(uint32_t*)(MENU_BASE+L.open)){
   static const unsigned nav[][2]={{38,16},{104,16},{39,32},{102,32},{40,64},{98,64},{37,128},{100,128},{13,16384},{101,16384},{8,8192},{96,8192},{27,8192},{33,1024},{34,2048},{36,256},{35,512},{45,32768},{46,4096},{113,2}};
   for(int i=0;i<sizeof nav/sizeof nav[0];i++)if(tapped(nav[i][0]))b|=nav[i][1];
  }
 }
 memset(pad,0,96);memcpy(pad,&b,4);
 pad[4]=128+127*a.left_x;pad[5]=128-127*a.left_y;pad[6]=128+127*a.right_x;pad[7]=128-127*a.right_y;
 pad[8]=255*a.left_trigger;pad[9]=255*a.right_trigger;pad[0x4c]=1;return 0;
}
