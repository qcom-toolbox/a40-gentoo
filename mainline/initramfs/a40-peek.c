/* peek ADDR [COUNT]: print COUNT 32-bit words from physical ADDR via /dev/mem */
typedef long s64; typedef unsigned long u64; typedef unsigned int u32;
static s64 sc(s64 n,s64 a,s64 b,s64 c,s64 d,s64 e,s64 f){register s64 x8 asm("x8")=n,x0 asm("x0")=a,x1 asm("x1")=b,x2 asm("x2")=c,x3 asm("x3")=d,x4 asm("x4")=e,x5 asm("x5")=f;
 asm volatile("svc 0":"+r"(x0):"r"(x8),"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5):"memory");return x0;}
static u64 hx(const char*s){u64 v=0;if(s[0]=='0'&&s[1]=='x')s+=2;for(;*s;s++){int c=*s;v=v*16+(c<='9'?c-'0':(c|32)-'a'+10);}return v;}
static void w(const char*s){u64 n=0;while(s[n])n++;sc(64,1,(s64)s,n,0,0,0);}
static void ph(u64 v,int d){char b[17];for(int i=d-1;i>=0;i--){int x=v&15;b[i]=x<10?'0'+x:'a'+x-10;v>>=4;}b[d]=0;w(b);}
__attribute__((naked)) void _start(void){asm("mov x0, sp\n b cmain");}
void cmain(s64*sp){int argc=sp[0];char**argv=(char**)(sp+1);
 if(argc<2){w("usage: peek ADDR [COUNT]\n");sc(93,1,0,0,0,0,0);}
 u64 a=hx(argv[1]),cnt=argc>2?hx(argv[2]):1,pg=a&~0xfffUL;
 s64 fd=sc(56,-100,(s64)"/dev/mem",0x101002 /*O_RDWR|O_SYNC*/,0,0,0);
 if(fd<0){w("open /dev/mem failed\n");sc(93,1,0,0,0,0,0);}
 s64 m=sc(222,0,(a-pg)+cnt*4+4096,1/*PROT_READ*/,1/*MAP_SHARED*/,fd,pg);
 if(m<0&&m>-4096){w("mmap failed\n");sc(93,1,0,0,0,0,0);}
 for(u64 i=0;i<cnt;i++){volatile u32*p=(volatile u32*)(m+(a-pg)+i*4);w("0x");ph(a+i*4,8);w(": 0x");ph(*p,8);w("\n");}
 sc(93,0,0,0,0,0,0);}
