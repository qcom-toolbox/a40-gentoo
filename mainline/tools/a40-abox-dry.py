# ABOX silent dry run: RDMA0 -> SPUS0 -> SIFS1 -> UAIF3 (I2S master, 48 kHz 16-bit stereo).
import mmap,os,time,sys
fd=os.open("/dev/mem",os.O_RDWR|os.O_SYNC)
def M(base,size): return memoryview(mmap.mmap(fd,size,mmap.MAP_SHARED,mmap.PROT_READ|mmap.PROT_WRITE,offset=base)).cast("I")
cmu=M(0x14800000,0x8000); ab=M(0x14a50000,0x3000); buf=M(0xe9400000,0x10000)
R=lambda m,o:m[o//4]
def W(m,o,v): m[o//4]=v
# clocks: AUDIF = PLL/48 = 24.576 MHz, UAIF3 = AUDIF/16 = 1.536 MHz
W(cmu,0x1800,(R(cmu,0x1800)&~0x1ff)|47); W(cmu,0x1824,(R(cmu,0x1824)&~0x1f)|15); W(cmu,0x1014,R(cmu,0x1014)&~1)
for i in range(0x10000//4): buf[i]=0          # silence
W(ab,0x40,(R(ab,0x40)&~(0xf<<12))|(2<<12))    # UAIF SPK3 <- SIFS1
W(ab,0x280,0x5ff8); W(ab,0x284,0x5ff8)            # SIFS rate counters (2*ACLK/48k-7)
W(ab,0x534,0x0904F000)                        # UAIF3 CTRL1: I2S, 16-bit, 2 slots
W(ab,0x530,0x01000004)                        # UAIF3 CTRL0: master
RD=0x1000
W(ab,RD+0x08,0xe9400000); W(ab,RD+0x0c,0xe9410000); W(ab,RD+0x10,0x1000); W(ab,RD+0x14,0xe9400000)
DC=R(ab,0x34); W(ab,0x34,int(sys.argv[2],0) if len(sys.argv)>2 else 0); [W(ab,o,1) for o in (0x600,0x620,0x640,0x660)]; W(ab,0x10,1); time.sleep(0.01); print("SYSPOWER status",hex(R(ab,0x14)))
B4=0; SB=int(sys.argv[1],0) if len(sys.argv)>1 else 0; W(ab,RD+0x20,SB)
c0=R(ab,RD); cfg=(c0&~((0x1f<<8)|(0xf<<19)|0x30|(1<<13)))|(9<<8)|(8<<19)|0x20|(B4<<4); W(ab,RD,cfg); W(ab,RD,cfg|1); print("RDMA0 ctrl0 =",hex(R(ab,RD)))                     # RDMA0 enable
W(ab,0x530,R(ab,0x530)|1)                     # UAIF3 SPK enable
gp=M(0x148f0000,0x1000); gp[0x40//4]=(gp[0x40//4]&~0xffff)|0x2222; print("gpb2 CON",hex(gp[0x40//4]),"PUD",hex(gp[0x48//4])); lv=set(gp[0x44//4]&0xf for _ in range(2000)); print("gpb2 pin levels seen while running:",sorted(lv))
samples=[]
t=time.time()
while time.time()-t<0.2:
    samples.append(tuple(hex(R(ab,RD+o)) for o in (0x0,0x8,0x10,0x14,0x20,0x30,0x34,0x38,0x3c)))
    time.sleep(0.02)
W(ab,0x530,R(ab,0x530)&~1); W(ab,RD,c0); W(ab,0x10,0); W(ab,0x34,DC)
print("RDMA0 ctrl0 before",hex(c0)); print(samples)
print("after stop: RDMA0 status",hex(R(ab,RD+0x30)),"UAIF3",hex(R(ab,0x530)),hex(R(ab,0x534)),hex(R(ab,0x53c)),"ROUTE0",hex(R(ab,0x40)))
