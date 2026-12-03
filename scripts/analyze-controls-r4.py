#!/usr/bin/env python3
"""Read stock control tables and disassemble GT9772 offline inside the container."""
import hashlib, io, json, lzma, struct
from pathlib import Path
from elftools.elf.elffile import ELFFile
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

root=Path('/work'); out=root/'output/r4'; out.mkdir(exist_ok=True)
result={}
for model, offsets in [('ov13b10p720s20179',[0x59c0,0x59c8,0x59d8]),
                        ('gc02m3p720s20117',[0x59c8,0x59d0,0x59e0])]:
    p=root/'stock/reference/odm/lib64'/('libsensor_'+model+'.so')
    data=p.read_bytes();elf=ELFFile(io.BytesIO(data))
    def read(addr,n):
        for seg in elf.iter_segments():
            if seg['p_type']=='PT_LOAD' and seg['p_vaddr']<=addr and addr+n<=seg['p_vaddr']+seg['p_filesz']:
                return seg.data()[addr-seg['p_vaddr']:][:n]
        raise ValueError((addr,n))
    tables={}
    for name,offset in zip(['exposure','gain','frame_length'],offsets):
        descriptor=struct.unpack('<Q',read(offset,8))[0]
        table,count=struct.unpack('<QH',read(descriptor,10))
        assert 0<count<16
        tables[name]=list(struct.iter_unpack('<HH',read(table,count*4)))
    result[model]={'sha256':hashlib.sha256(data).hexdigest(),'default_control_tables':tables}

p=root/'stock/odm-complete/lib64/libvcm_gt9772.so'
data=p.read_bytes();elf=ELFFile(io.BytesIO(data))
symbols=list(elf.get_section_by_name('.dynsym').iter_symbols())
entry=next(s for s in symbols if s.name=='gt9772_drv_entry')['st_value']
for seg in elf.iter_segments():
    if seg['p_type']=='PT_LOAD' and seg['p_vaddr']<=entry<seg['p_vaddr']+seg['p_filesz']:
        voltage,mode=struct.unpack('<II',seg.data()[entry-seg['p_vaddr']:][:8])
assert (voltage,mode)==(3,2)
debug=ELFFile(io.BytesIO(lzma.decompress(elf.get_section_by_name('.gnu_debugdata').data())))
cs=Cs(CS_ARCH_ARM64,CS_MODE_ARM); lines=[]
for sym in debug.get_section_by_name('.symtab').iter_symbols():
    if not sym.name.startswith('gt9772_drv_') or not sym['st_size']: continue
    addr=sym['st_value'];lines.append('\n'+sym.name)
    for seg in elf.iter_segments():
        if seg['p_type']=='PT_LOAD' and seg['p_vaddr']<=addr<seg['p_vaddr']+seg['p_filesz']:
            code=seg.data()[addr-seg['p_vaddr']:][:sym['st_size']]
            lines.extend(f'{i.address:#x}: {i.mnemonic} {i.op_str}' for i in cs.disasm(code,addr))
(out/'gt9772-disassembly.txt').write_text('\n'.join(lines)+'\n')
result['gt9772']={'sha256':hashlib.sha256(data).hexdigest(),'entry_voltage_code':voltage,
    'entry_work_mode':mode,'i2c_7bit':12,'initialization':[[237,171],[6,132],[7,1],[8,85]],
    'position':{'range':[0,1023],'registers':[3,4],'high_mask':3},
    'method':'Read entry and inspect ARM64 create/delete/set_pos disassembly; not a guessed compatible driver'}
result['bayer_enum_reference']={'repo':'https://github.com/MotorolaMobilityLLC/vendor-sprd-modules-libcamera',
    'commit':'513c346739bbaae5f7d73ccbcdffd9a851d18bd0','file':'sensor/inc/sensor_drv_u.h',
    'enums':{'GR':0,'R':1,'B':2,'GB':3},'stock_module_pattern':{'ov13b10':2,'gc02m3':1}}
(out/'control-provenance.json').write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps(result,indent=2))
