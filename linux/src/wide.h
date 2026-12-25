// K7 only. read_file verifies the two exact input hashes before this is called.
// With no low VA available, widen mov r32,imm32 into a nearby movabs/jmp island.
// No extra stack access, no flags changed, no live scratch registers.
#define WIDE_BASE (CAVE_BASE+0x100000)
#define ISLAND_SIZE 0xa000u
static int widen_k7(uint8_t *records,unsigned count){
 uint8_t *pool=alloc_at(WIDE_BASE,ISLAND_SIZE);
 if(!pool)return 0;
 // Three secondary reads share immediate operands with the menu.
 // Preserve their full-width values before those operands become displacements.
 const unsigned site[]={0x9e68,0x9fb6,0xa0a2};
 for(unsigned i=0;i<3;i++){
  uint8_t *a=(void*)(CAVE_BASE+site[i]),*b=pool+16*(2484+i);
  uint32_t off=i?0x3eb0:0x3f59;
  int32_t rel;memcpy(&rel,a+2,4);
  if(a[0]!=0x8b||a[1]!=(i?5:0x3d)||(uintptr_t)(a+6)+rel!=MENU_BASE+off)return 0;
  uintptr_t value=0;
  for(unsigned j=0;j<count;j++){
   uint8_t *r=records+j*16;
   if(!r[0]&&r[1]<=1&&lan_word(r+4)==off){
    uint64_t v;memcpy(&v,r+8,8);
    if(v>=LOW_SIZE)return 0;
    value=g_low+v-(r[1]?0x400000:0);
   }
  }
  if(!value||(uint32_t)value!=lan_word((void*)(MENU_BASE+off)))return 0;
  b[0]=0x48;b[1]=i?0xb8:0xbf;memcpy(b+2,&value,8);
  b[10]=0xe9;rel=(intptr_t)(a+6)-(intptr_t)(b+15);memcpy(b+11,&rel,4);
  a[0]=0xe9;rel=(intptr_t)b-(intptr_t)(a+5);memcpy(a+1,&rel,4);a[5]=0x90;
 }
 unsigned n=0,ext=0;
 for(unsigned i=0;i<count;i++){
  const uint8_t *p=records+16*i;
  if(p[1]>1)continue;
  uint32_t off;uint64_t v;
  memcpy(&off,p+4,4);memcpy(&v,p+8,8);
  if(p[0]||off<2||off>0xfa000-4||v>=LOW_SIZE||n>=2484)return 0;
  uint8_t *imm=(void*)(MENU_BASE+off);
  uint64_t ptr=g_low+v-(p[1]?0x400000:0);
  uint32_t orig;memcpy(&orig,imm,4);
  if(orig!=(uint32_t)ptr||imm[-1]<0xb8||imm[-1]>0xbf)return 0;
  // 0x12636 is preceded by a branch displacement 0x41, not REX.B.
  int high=imm[-2]==0x41 && off!=0x12636;
  ext+=high;
  uint8_t *b=pool+16*n++;
  b[0]=high?0x49:0x48;b[1]=imm[-1];memcpy(b+2,&ptr,8);
  b[10]=0xe9;
  int32_t back=(int32_t)((intptr_t)(imm+4)-(intptr_t)(b+15));
  memcpy(b+11,&back,4);
  if(high)imm[-2]=0x90;
  imm[-1]=0xe9;
  int32_t there=(int32_t)((intptr_t)b-(intptr_t)(imm+4));
  memcpy(imm,&there,4);
 }
 if(n!=2484||ext!=39||mprotect(pool,ISLAND_SIZE,PROT_READ|PROT_EXEC))return 0;
 LOG("K7 wide mode: %u addresses, %u extended registers",n,ext);
 return 1;
}
static void reserve_k7(void){
 if(g_low)return;
 // Ask for a hint without replacing any mapping. Reject out-of-range returns.
 void *p=mmap((void*)0x1000000,LOW_SIZE,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE|MAP_32BIT,-1,0);
 if(p!=MAP_FAILED){
  if((uintptr_t)p>=0x800000&&(uintptr_t)p<=0x100000000ULL-LOW_SIZE)g_low=(uintptr_t)p;
  else munmap(p,LOW_SIZE);
 }
 if(!g_low)g_low=(uintptr_t)alloc_at(WIDE_BASE+0x10000,LOW_SIZE);
 LOG("R3 reserved %p (%s)",(void*)g_low,!g_low?"failed":g_low>UINT32_MAX?"wide":"low");
}
