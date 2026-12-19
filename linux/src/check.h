static void LOG(const char*fmt,...){
 FILE*f=fopen(g_log_path,"a");if(!f)return;va_list args;va_start(args,fmt);vfprintf(f,fmt,args);va_end(args);fputc(10,f);fclose(f);
}
#include "digests.h"
static uint8_t*read_file(const char*name,size_t*size){
 char path[MAX_PATH+80];snprintf(path,sizeof path,"%s/%s",g_dir,name);
 for(size_t i=0;i<sizeof manifest/sizeof manifest[0];i++)if(!strcmp(name,manifest[i].name)){
  FILE*f=fopen(path,"rb");if(!f)return NULL;size_t n=manifest[i].n;uint8_t*b=calloc(1,n+1),sha[32];
  int ok=b&&fread(b,1,n,f)==n&&fgetc(f)==EOF&&SHA256(b,n,sha)&&!memcmp(sha,manifest[i].digest,32);
  fclose(f);if(!ok){free(b);LOG("K7 file mismatch: %s",name);return NULL;}*size=n;return b;
 }return NULL;
}
static int seal(const uint8_t*b,size_t n){
 if(n!=0x17e020||memcmp(b+0x17d9f0,"SEAL\1\0\0\0",8))return 0;
 uint8_t full[32],text[32],ro[32];
 if(!SHA256(b,n,full)||!SHA256(b+4096,0xf9d92,text)||!SHA256(b+0x118a60,0x617e4,ro))return 0;
 if(memcmp(text,b+0x17dbb8,32)||memcmp(ro,b+0x17d9f8,32))return 0;
 uint8_t*q=(void*)(CTRL_BASE+0x180);memcpy(q+8,full,32);memcpy(q+40,b+0x17da18,16);memcpy(q+56,text,32);
 ((uint32_t*)q)[1]=7;memcpy(q,"TEST",4);return 1;
}
#define SCE_ERR(e) ((int)(0x80020000u | (e)))
static void data_path(const char*s,char*out,size_t n){
 if(!s||strncmp(s,"/data/leonida",13)||strstr(s,"..")||snprintf(out,n,"%s%s",g_dir,s)>=(int)n)*out=0;
}
static int imp_gettimeofday(int64_t*tv){struct timeval t;gettimeofday(&t,NULL);tv[0]=t.tv_sec;tv[1]=t.tv_usec;return 0;}
static int imp_utc_to_local(int64_t t,int64_t*l,int64_t*z,int64_t*d){
 struct tm m={0};localtime_r(&t,&m);if(l)*l=t+m.tm_gmtoff;if(z)*z=m.tm_gmtoff;if(d)*d=0;return 0;
}
