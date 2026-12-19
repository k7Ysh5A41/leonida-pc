static int fav_valid(const unsigned char*p,int n){
 if(n<16||n>6416||memcmp(p+4,"FAV1",4)||n!=16+32*(*(const uint16_t*)(p+8)))return 0;
 uint32_t sum=2166136261u;
 for(int i=8;i<n;i++)if(i<12||i>=16)sum=(sum^p[i])*16777619u;
 if(lan_word(p+12)!=sum)return 0;
 for(int i=16;i<n;i+=32)if(!(lan_word(p+i)|lan_word(p+i+4))||lan_word(p+i+8)>=0x50000000)return 0;
 return 1;
}
static int favorites(Mailbox*r,uint32_t*len){
 const char*name="/data/leonida/config/favorites.cfg";uint8_t tmp[6417];void*p=(void*)r->ptr;
 if(r->cap!=6416||r->len>6416||r->ptr!=MENU_BASE+0x186a18)return FS_EINVAL;
 if(r->op==17){
  long n=fs_load(name,tmp,sizeof tmp);if(n<0)return n;
  if(!fav_valid(tmp,n))return FS_EINVAL;
  memcpy(p,tmp,n);*len=n;return 0;
 }
 if(!fav_valid(p,r->len))return FS_EINVAL;
 *len=r->len;return fs_save(name,p,*len);
}
