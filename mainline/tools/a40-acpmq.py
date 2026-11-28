# Send one command on an ACPM queue channel (AP->APM = table rx_*), wait for reply (APM->AP = table tx_*).
import mmap,os,time,sys,struct
fd=os.open("/dev/mem",os.O_RDWR|os.O_SYNC)
s=mmap.mmap(fd,0x1b000,mmap.MAP_SHARED,mmap.PROT_READ|mmap.PROT_WRITE,offset=0x02052000)
mb=mmap.mmap(fd,0x1000,mmap.MAP_SHARED,mmap.PROT_READ|mmap.PROT_WRITE,offset=0x11c40000)
v=memoryview(s).cast("I"); m=memoryview(mb).cast("I")
CH=int(sys.argv[1]); cmd=[int(x,0) for x in sys.argv[2:6]]; seq=int(sys.argv[6]) if len(sys.argv)>6 else 7
b=0x216c+0x48*CH; w=[v[b//4+i] for i in range(18)]
RR,RF,RB,TR,TF,TB,QL,EL=w[4],w[5],w[6],w[10],w[11],w[12],w[13],w[14]
logf=v[0x540c//4]
f=v[RF//4]; r=v[RR//4]; nf=(f+1)%QL
assert nf!=r, "queue full"
cmd[0]|=seq<<16
for j,x in enumerate(cmd): v[(RB+EL*f)//4+j]=x
v[RF//4]=nf
m[0x08//4]=(1<<CH)<<16
t=time.time()
while time.time()-t<0.5:
    if v[TF//4]!=v[TR//4] or (m[0x28//4]&(1<<CH)): break
dt=(time.time()-t)*1e3
print("ch%d sent %s; AP->APM r/f %d/%d; APM->AP r/f %d/%d; INTSR1 %#x; %.2f ms"%(CH,[hex(x) for x in cmd],v[RR//4],v[RF//4],v[TR//4],v[TF//4],m[0x28//4],dt))
i=v[TR//4]
while i!=v[TF//4]:
    print("  reply[%d]"%i,[hex(v[(TB+EL*i)//4+j]) for j in range(4)]); i=(i+1)%QL
v[TR//4]=v[TF//4]; m[0x20//4]=1<<CH
for k in range(logf,v[0x540c//4]):
    e=[v[(0x5410+16*(k%0x1bf))//4+j] for j in range(4)]
    print("  log",hex(k),b"".join(struct.pack("<I",x) for x in e[1:3]).split(b"\0")[0].decode("ascii","replace"),hex(e[3]))
