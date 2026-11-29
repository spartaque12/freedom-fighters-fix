# usage: python dis.py <exe> <va_hex> <count>   - disassemble count insns at VA
import sys, pefile, capstone
pe = pefile.PE(sys.argv[1], fast_load=True)
va = int(sys.argv[2], 16); n = int(sys.argv[3])
data = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for i, ins in enumerate(md.disasm(data[va-base:va-base+n*16], va)):
    if i >= n: break
    print(f"{ins.address:08X}  {ins.bytes.hex():<20} {ins.mnemonic} {ins.op_str}")
