# Read 16-bit big-endian registers from an I2C device: i2crd.py BUS ADDR REG [REG...]
import fcntl,os,sys,struct,ctypes
I2C_RDWR=0x0707
class msg(ctypes.Structure): _fields_=[("addr",ctypes.c_uint16),("flags",ctypes.c_uint16),("len",ctypes.c_uint16),("buf",ctypes.c_void_p)]
class rdwr(ctypes.Structure): _fields_=[("msgs",ctypes.c_void_p),("nmsgs",ctypes.c_uint32)]
bus,addr=int(sys.argv[1]),int(sys.argv[2],0)
fd=os.open("/dev/i2c-%d"%bus,os.O_RDWR)
for r in sys.argv[3:]:
    reg=int(r,0); w=ctypes.create_string_buffer(bytes([reg]),1); rb=ctypes.create_string_buffer(2)
    m=(msg*2)(msg(addr,0,1,ctypes.addressof(w)),msg(addr,1,2,ctypes.addressof(rb)))
    try:
        fcntl.ioctl(fd,I2C_RDWR,rdwr(ctypes.addressof(m),2)); print("reg 0x%02x = 0x%04x"%(reg,struct.unpack(">H",rb.raw)[0]))
    except OSError as e: print("reg 0x%02x: %s"%(reg,e))
