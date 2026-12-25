static void* hook_menu(uint64_t rva, void* fn, uint8_t* stub)
{
	static const uint8_t prologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56};
	uint8_t* at = (uint8_t*)(MENU_BASE + rva);
	if (memcmp(at, prologue, sizeof(prologue))) {
		LOG("button names: unexpected code at menu+%llx", (unsigned long long)rva);
		return NULL;
	}
	uint8_t* tramp = stub + 16;
	memcpy(stub, "\xff\x25\0\0\0\0", 6), memcpy(stub + 6, &fn, 8);
	memcpy(tramp, prologue, 8);
	uint64_t back = (uint64_t)(at + 8);
	memcpy(tramp + 8, "\xff\x25\0\0\0\0", 6), memcpy(tramp + 14, &back, 8);
	int32_t rel = (int32_t)((intptr_t)stub - (intptr_t)(at + 5));
	uint8_t jmp[8] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
	memcpy(jmp + 1, &rel, 4);
	memcpy(at,jmp,sizeof jmp);
	return tramp;
}
static atomic_int keyboardMode=1;
typedef int (*Field)(uintptr_t,void*,const char*,unsigned,uintptr_t,void*);
static Field field;
static char* (*buttons)(char*,char*,const char*);
static char* (*comboLabel)(char*,char*);
static char* show_combo(char*dst,char*end){
 if(!keyboardMode)return comboLabel(dst,end);
 return open_key(dst,end);
}
static char* cn_buttons(char*dst,char*end,const char*src){
 char*r=buttons(dst,end,src);return keyboardMode&&r&&r>=dst&&r<=end?key_names(dst,r):r;
}
static uint8_t dictionary[0x20000];
static uint32_t entries;
static const char* translate_span(const char*s,size_t n){
 uint32_t h=fnv1a(s,n),lo=0,hi=entries;
 while(lo<hi){
  uint32_t m=(lo+hi)/2;const uint8_t*p=dictionary+8+m*8;
  uint32_t key=lan_word(p);
  if(key==h)return (const char*)dictionary+lan_word(p+4);
  if(key<h)lo=m+1;else hi=m;
 }
 return NULL;
}
static const char* localize(const char*s,char*out,size_t cap){
 const char*p=s;size_t used=0;
 while(*p){
  size_t n=*p=='<'?strcspn(p,">"):strcspn(p,"<");
  const char*t=*p=='<'?NULL:translate_span(p,n);
  if(*p=='<'&&p[n])n++;
  size_t k=t?strlen(t):n;
  if(k>=cap-used)return s;
  memcpy(out+used,t?t:p,k);used+=k;p+=n;
 }
 out[used]=0;return out;
}
static int cn_field(uintptr_t movie,void*obj,const char*name,unsigned type,uintptr_t value,void*out){
 if(type==6&&value&&name&&(!strcmp(name,"htmlText")||!strcmp(name,"text"))){
  const char*raw=(const char*)value;size_t len=strnlen(raw,6144);
  char localized[6144];
  if(len&&len<6144&&entries){
   raw=localize(raw,localized,sizeof localized);value=(uintptr_t)raw;
  }
  if(len&&len<6144&&strpbrk(raw,"\xE2\xE3\xE4\xE5\xE6\xE7\xE8\xE9\xEF")){
   _Alignas(16) uint8_t temp[48]={0};
   field(movie,obj,"embedFonts",2,1,temp);
   char text[6400],*d=text;const char*s=raw;
   if(!strcmp(name,"htmlText")){
    while(*s){
     if(!strncmp(s,"$font",5)&&s[5]>='0'&&s[5]<='9'){
      memcpy(d,"$font0",6);d+=6;s+=5;while(*s>='0'&&*s<='9')s++;
     }else *d++=*s++;
    }
    *d=0;
   }else{
    if(strpbrk(raw,"<>&"))return field(movie,obj,name,type,value,out);
    snprintf(text,sizeof text,"<font face=\"$font0\">%s</font>",raw);
   }
   return field(movie,obj,"htmlText",type,(uintptr_t)text,out);
  }
 }
 return field(movie,obj,name,type,value,out);
}
static int cn_setup(void){
 int line=0,col=0;unsigned dropped=0;uint32_t bytes=0;
 int status=lg_build(dictionary,sizeof dictionary,&bytes,&line,&col,&dropped);
 if(!status)entries=lan_word(dictionary);
 LOG("R4 Chinese status=%d entries=%u",status,entries);
 uint8_t*stubs=(void*)(CTRL_BASE+0xf0000);
 comboLabel=hook_menu(0xae04b,show_combo,stubs);
 buttons=hook_menu(0xb94cc,cn_buttons,stubs+64);
 field=hook_menu(0xf01b9,cn_field,stubs+320);
 if(!field||!buttons||!comboLabel)return 0;
 return !mprotect(stubs,4096,PROT_READ|PROT_EXEC);
}
static atomic_uint hot;
static void k7_keys(void){
 unsigned k=atomic_exchange(&hot,0);
 if(!k||!*(uint32_t*)(MENU_BASE+0x17cc68))return;
 #define STATE(offset) (*(volatile uint32_t*)(MENU_BASE+(offset)))
 if(STATE(0x17fae0)&1)return;
 if(k&2)STATE(0x18cb10)=!STATE(0x18cb10);
 if(k&4)STATE(0x191b90)=!STATE(0x191b90);
 if(!STATE(0x17fae0)){
  if(k&1)STATE(0x195ce0)=1;
  if((k&8)&&!STATE(0x17fbec)&&!STATE(0x17fb40))STATE(0x17fbec)=11;
 }
 if(k&6)STATE(0x19bf28)++;
 LOG("keys=%u noclip=%u god=%u",k,STATE(0x18cb10),STATE(0x191b90));
 #undef STATE
}
