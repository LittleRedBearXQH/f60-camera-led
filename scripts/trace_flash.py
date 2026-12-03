#!/usr/bin/env python3
"""Execute stock ARM64 code in Unicorn; every kernel/PMIC call is mocked.

No device access. ELF relocations and calls retain original instruction offsets.
"""
import json
import struct
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import *

MODULE = Path('/work/stock/reference/vendor_dlkm/lib/modules/flash_ic_ump9620.ko')
X = [UC_ARM64_REG_X0 + i for i in range(29)] + [UC_ARM64_REG_X29, UC_ARM64_REG_X30]

def trace(name, ledmask=1, index=0, element=0, inject_call=None):
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.mem_map(0x100000, 0x1000000)
    with MODULE.open('rb') as f:
        elf = ELFFile(f)
        sections = list(elf.iter_sections())
        bases = {i: 0x100000 + i * 0x10000 for i,s in enumerate(sections) if s['sh_flags'] & 2}
        symtab = elf.get_section_by_name('.symtab')
        symbols = list(symtab.iter_symbols())
        extern = {}
        for i,s in enumerate(symbols):
            if s['st_shndx'] == 'SHN_UNDEF':
                extern[i] = 0x600000 + i * 0x100
        def address(sidx, addend=0):
            s = symbols[sidx]
            if s['st_shndx'] == 'SHN_UNDEF': return extern[sidx] + addend
            if s['st_shndx'] == 'SHN_ABS': return s['st_value'] + addend
            return bases[s['st_shndx']] + s['st_value'] + addend
        for i,base in bases.items():
            if sections[i]['sh_type'] != 'SHT_NOBITS': uc.mem_write(base, sections[i].data())
        calls = {}
        for relsec in sections:
            if relsec['sh_type'] != 'SHT_RELA' or relsec['sh_info'] not in bases: continue
            for r in relsec.iter_relocations():
                p = bases[relsec['sh_info']] + r['r_offset']
                value = address(r['r_info_sym'], r['r_addend'])
                typ = r['r_info_type']
                if typ in (282, 283):
                    calls[p] = symbols[r['r_info_sym']].name
                    continue
                if typ == 257: uc.mem_write(p, struct.pack('<Q', value)); continue
                if typ == 261: uc.mem_write(p, struct.pack('<I', (value-p)&0xffffffff)); continue
                insn = struct.unpack('<I', uc.mem_read(p,4))[0]
                if typ == 275:
                    imm = ((value>>12) - (p>>12)) & 0x1fffff
                    insn = (insn & ~((3<<29)|(0x7ffff<<5))) | ((imm&3)<<29) | ((imm>>2)<<5)
                elif typ == 277:
                    insn = (insn & ~(0xfff<<10)) | ((value&0xfff)<<10)
                elif typ in (278,284,285,286,299):
                    shift = {278:0,284:1,285:2,286:3,299:4}[typ]
                    insn = (insn & ~(0xfff<<10)) | (((value&0xfff)>>shift)<<10)
                else: raise ValueError(('unsupported relocation',typ))
                uc.mem_write(p,struct.pack('<I',insn))
        function = next(s for s in symbols if s.name == name)
        start = bases[function['st_shndx']] + function['st_value']
        def wr(addr,val): uc.mem_write(addr,struct.pack('<Q',val))
        def reg(i): return uc.reg_read(X[i])
        def cstr(addr): return bytes(uc.mem_read(addr,128)).split(b'\0',1)[0].decode(errors='replace')
        data,pdev,element_ptr = 0x700000,0x710000,0x720000
        wr(data,0x730000)
        wr(data+48,ledmask)
        wr(pdev+112,0x740000)
        wr(pdev+784,0x750000)
        uc.mem_write(element_ptr,struct.pack('<HHI',element,0,element))
        uc.reg_write(UC_ARM64_REG_SP,0x900000)
        uc.reg_write(UC_ARM64_REG_X18,0x910000)
        uc.reg_write(UC_ARM64_REG_X30,0xa00000)
        uc.reg_write(UC_ARM64_REG_X0,pdev if name.endswith('_probe') else data)
        uc.reg_write(UC_ARM64_REG_X1,index)
        uc.reg_write(UC_ARM64_REG_X2,element_ptr)
        result=[]
        call_count=0
        def hook(uc,pc,size,user):
            nonlocal call_count
            if pc in calls:
                sym=calls[pc]
                retval=0
                if sym in ('regmap_update_bits_base','regmap_write'):
                    row={'pc':hex(pc-bases[function['st_shndx']]),'op':sym,'reg':hex(reg(1))}
                    if sym=='regmap_update_bits_base': row.update(mask=hex(reg(2)&0xffffffff),value=hex(reg(3)&reg(2)&0xffffffff))
                    else: row['value']=hex(reg(2)&0xffffffff)
                    call_count+=1
                    if inject_call==call_count: retval=-5;row['mock_error']=-5
                    result.append(row)
                elif sym=='devm_kmalloc': retval=data
                elif sym=='dev_get_regmap': retval=0x730000
                elif sym=='of_property_read_variable_u32_array':
                    key=cstr(reg(1))
                    val=ledmask if 'torch' in key else 0
                    uc.mem_write(reg(2),struct.pack('<I',val))
                    result.append({'property':key,'mock_value':val})
                    retval=1
                elif sym in ('printk','sprd_flash_register'): pass
                else: raise RuntimeError(('unexpected kernel call',sym,hex(pc)))
                uc.reg_write(UC_ARM64_REG_X0,retval&0xffffffffffffffff)
                uc.reg_write(UC_ARM64_REG_PC,pc+4)
            elif struct.unpack('<I',uc.mem_read(pc,4))[0]&0xffffffe0 == 0xd5384100:
                dest=struct.unpack('<I',uc.mem_read(pc,4))[0]&31
                uc.reg_write(X[dest],0x760000)
                uc.reg_write(UC_ARM64_REG_PC,pc+4)
        uc.hook_add(UC_HOOK_CODE,hook)
        uc.emu_start(start,0xa00000,count=10000)
        if uc.reg_read(UC_ARM64_REG_PC)!=0xa00000: raise RuntimeError('execution did not return')
        return {'function':name,'ledmask':ledmask,'index':index,'element':element,'trace':result,'return':reg(0)&0xffffffff}

if __name__=='__main__':
    traces=[]
    for short in ('probe','open_torch','close_torch','open_preflash','close_preflash','open_highlight','close_highlight','cfg_value_torch','cfg_value_preflash','cfg_value_highlight'):
        for mask in (0,1):
            for level in ((0,1,15,31,65535) if short.startswith('cfg_') else (0,)):
                traces.append(trace('sprd_flash_ump9620_'+short,mask,index=1,element=level))
    Path('/work/output/flash-traces.json').write_text(json.dumps(traces,indent=2)+'\n')
    for t in traces:
        if t['element']!=0: continue
        print(t['function'], 'mask='+str(t['ledmask']), json.dumps(t['trace']))
