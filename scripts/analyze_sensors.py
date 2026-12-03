#!/usr/bin/env python3
"""Offline extraction/emulation of stock sensor libraries; no hardware access."""
import io,json,lzma,struct,hashlib
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE
from unicorn.arm64_const import *

def packed_rela(data):
    assert data[:4]==b'APS2'
    pos=4
    def sleb():
        nonlocal pos
        value=shift=0
        while True:
            byte=data[pos];pos+=1;value|=(byte&127)<<shift;shift+=7
            if not byte&128:break
        if byte&64:value-=1<<shift
        return value
    count=sleb();offset=sleb();done=0;addend=0
    while done<count:
        size=sleb();flags=sleb()
        delta=sleb() if flags&2 else None
        info=sleb() if flags&1 else None
        if flags&8 and flags&4:addend+=sleb()
        for i in range(size):
            offset+=delta if flags&2 else sleb()
            current_info=info if flags&1 else sleb()
            if flags&8:
                if not flags&4:addend+=sleb()
            else:addend=0
            yield offset,current_info,addend
            done+=1

def analyze(path, inject_dvdd_error=False):
    raw=path.read_bytes();elf=ELFFile(io.BytesIO(raw))
    debug=ELFFile(io.BytesIO(lzma.decompress(elf.get_section_by_name('.gnu_debugdata').data())))
    funcs={s.name:(s['st_value'],s['st_size']) for s in debug.get_section_by_name('.symtab').iter_symbols() if s['st_info']['type']=='STT_FUNC'}
    symbols=list(elf.get_section_by_name('.dynsym').iter_symbols())
    glob=next(s for s in symbols if s['st_info']['type']=='STT_OBJECT' and s['st_size']==152)
    def read(addr,n):
        for s in elf.iter_segments():
            if s['p_type']=='PT_LOAD' and s['p_vaddr']<=addr and addr+n<=s['p_vaddr']+s['p_filesz']:
                return raw[s['p_offset']+addr-s['p_vaddr']:][:n]
        raise ValueError(('out of file',hex(addr),n))
    def u64(addr):return struct.unpack('<Q',read(addr,8))[0]
    g=glob['st_value'];module=u64(g+0x78)
    resolution=u64(g+0x48)
    table_count=(u64(g+0x50)-resolution-8)//64
    tables=[]
    for i in range(table_count):
        base=resolution+8+i*64
        ptr=u64(base);count=struct.unpack('<I',read(base+8,4))[0]
        assert count<10000
        regs=[list(x) for x in struct.iter_unpack('<HH',read(ptr,count*4))] if ptr and count else []
        width,height=struct.unpack('<HH',read(base+28,4))
        if count or width or height:
            tables.append(dict(index=i,table_va=hex(ptr),count=count,width=width,height=height,registers=regs))
    result=dict(file=path.name,sha256=hashlib.sha256(raw).hexdigest(),symbols=funcs,
                global_va=hex(g),module_cfg_va=hex(module+8),module_cfg=list(read(module+8,80)),tables=tables)
    results={}
    for suffix in ('_drv_handle_create','_drv_power_on','_drv_identify','_drv_stream_on','_drv_stream_off'):
        fn=next((n for n in funcs if n.endswith(suffix)),None)
        if not fn:continue
        for on in ((0,1) if suffix=='_drv_power_on' else (0,)):
            uc=Uc(UC_ARCH_ARM64,UC_MODE_ARM);uc.mem_map(0,0x1000000)
            for seg in elf.iter_segments():
                if seg['p_type']=='PT_LOAD':uc.mem_write(seg['p_vaddr'],seg.data())
            extern={i:0x800000+i*0x100 for i,s in enumerate(symbols) if s['st_shndx']=='SHN_UNDEF'}
            hooks={}
            def apply(offset,info,addend):
                idx=info>>32;typ=info&0xffffffff
                sym=symbols[idx]
                value=extern[idx] if sym['st_shndx']=='SHN_UNDEF' else sym['st_value']
                if typ==1027:value=addend
                elif typ in (1025,1026,257):value+=addend
                else:raise ValueError(('relocation',typ))
                uc.mem_write(offset,struct.pack('<Q',value))
                if idx in extern and sym['st_info']['type']=='STT_FUNC':hooks[value]=sym.name
            for offset,info,addend in packed_rela(elf.get_section_by_name('.rela.dyn').data()):apply(offset,info,addend)
            for rel in elf.get_section_by_name('.rela.plt').iter_relocations():apply(rel['r_offset'],rel['r_info'],rel['r_addend'])
            # RELR entries require no changes at load bias zero.
            ctx=0x700000
            uc.mem_write(ctx+8,struct.pack('<Q',0x710000))
            uc.mem_write(ctx+200,struct.pack('<Q',module+8))
            uc.reg_write(UC_ARM64_REG_SP,0x900000)
            uc.reg_write(UC_ARM64_REG_X0,ctx);uc.reg_write(UC_ARM64_REG_X1,0x730000 if suffix=='_drv_handle_create' else on)
            uc.reg_write(UC_ARM64_REG_X30,0xa00000)
            uc.reg_write(UC_ARM64_REG_TPIDR_EL0,0x920000)
            trace=[]
            # ID values from the stock sensor-specific identify code.
            id_values={0x300a:0x56,0x300b:0x0d,0x300c:0x43,0x3107:0xee,0x3108:0x4b,0x3f0:2,0x3f1:3}
            def hook(uc,pc,size,unused):
                if pc not in hooks:return
                sym=hooks[pc];args=[uc.reg_read(UC_ARM64_REG_X0+i) for i in range(3)]
                retval=0
                if sym=='sensor_ic_drv_create':
                    uc.mem_write(args[1],struct.pack('<Q',ctx))
                elif sym.startswith('sensor_ic_set_match_'):
                    trace.append({'function':sym,'table_va':hex(args[2])})
                    if sym=='sensor_ic_set_match_trim_info':
                        result['trim_va']=hex(args[2])
                        result['trim_bytes']=list(uc.mem_read(args[2],256))
                        uc.emu_stop()
                elif sym.startswith('hw_sensor_'):
                    row={'function':sym,'args':args[1:]}
                    if sym=='hw_sensor_read_reg':retval=id_values.get(args[1],0);row['mock_result']=retval
                    if inject_dvdd_error and sym=='hw_sensor_set_dvdd_val' and args[1]==7:
                        retval=(-22)&((1<<64)-1);row['mock_result']=-22
                    trace.append(row)
                elif sym=='usleep':trace.append({'function':sym,'microseconds':args[0]})
                elif sym=='property_get':uc.mem_write(args[1],b'0\0');retval=1
                elif sym in ('__print_log','pthread_mutex_lock','pthread_mutex_unlock','sensor_ic_print_static_info'):pass
                else:raise ValueError(('unexpected external call',sym))
                uc.reg_write(UC_ARM64_REG_X0,retval)
                uc.reg_write(UC_ARM64_REG_PC,uc.reg_read(UC_ARM64_REG_X30))
            uc.hook_add(UC_HOOK_CODE,hook)
            start=funcs[fn][0]
            try:
                uc.emu_start(start,0xa00000,count=100000)
                assert suffix=='_drv_handle_create' or uc.reg_read(UC_ARM64_REG_PC)==0xa00000
                results[fn+':'+str(on)]={'trace':trace,'return':uc.reg_read(UC_ARM64_REG_X0)}
            except Exception as exc:
                results[fn+':'+str(on)]={'trace':trace,'error':str(exc),'pc':hex(uc.reg_read(UC_ARM64_REG_PC))}
    result['emulation']=results
    return result

if __name__=='__main__':
    output=Path('/work/output/sensor-analysis');output.mkdir(exist_ok=True)
    for p in sorted(Path('/work/stock/reference/odm/lib64').glob('libsensor_*p720*.so')):
        data=analyze(p)
        (output/(p.stem+'.json')).write_text(json.dumps(data,indent=2)+'\n')
        print(p.name,[(x['index'],x['count'],x['width'],x['height']) for x in data['tables']])
        for fn,value in data['emulation'].items(): print(fn,json.dumps(value))
