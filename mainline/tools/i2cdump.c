/* i2cdump DEV ADDR: read registers 0x00-0xff (one byte each) */
typedef long s64;
static s64 sc(s64 n,s64 a,s64 b,s64 c){register s64 x8 asm("x8")=n,x0 asm("x0")=a,x1 asm("x1")=b,x2 asm("x2")=c;asm volatile("svc 0":"+r"(x0):"r"(x8),"r"(x1),"r"(x2):"memory");return x0;}
static void w(const char*s,int n){sc(64,1,(s64)s,n);}
static int hx(const char*s){int v=0;if(s[0]=='0'&&s[1]=='x')s+=2;for(;*s;s++)v=v*16+(*s<='9'?*s-'0':(*s|32)-'a'+10);return v;}
__attribute__((naked)) void _start(void){asm("mov x0, sp\n b cmain");}
void cmain(s64*sp){char**av=(char**)(sp+1);const char*h="0123456789abcdef";
 s64 fd=sc(56,-100,(s64)av[1],2); if(fd<0){w("open failed\n",12);sc(93,1,0,0);}
 if(sc(29,fd,0x0706,hx(av[2]))<0){w("addr failed\n",12);sc(93,1,0,0);}
 for(int r=0;r<256;r++){unsigned char b=r,v;char o[4];
  if(r%16==0){o[0]=h[r>>4];o[1]='0';o[2]=':';w(o,3);}
  if(sc(64,fd,(s64)&b,1)!=1||sc(63,fd,(s64)&v,1)!=1){w(" --",3);}else{o[0]=' ';o[1]=h[v>>4];o[2]=h[v&15];w(o,3);}
  if(r%16==15)w("\n",1);}
 sc(93,0,0,0);}
