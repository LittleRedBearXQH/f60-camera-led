#!/usr/bin/env python3
"""Emulate the pure stock CFA parameter conversion. No hardware calls/writes."""
import io,json,lzma,struct,hashlib
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X30,UC_ARM64_REG_SP
root=Path('/work');p=root/'stock/odm-complete/lib64/libcampm_isp2.7.so'
data=p.read_bytes();elf=ELFFile(io.BytesIO(data))
dbg=ELFFile(io.BytesIO(lzma.decompress(elf.get_section_by_name('.gnu_debugdata').data())))
fn=next(s['st_value'] for s in dbg.get_section_by_name('.symtab').iter_symbols() if s.name=='_pm_cfa_convert_param')
fields=['bypass','grid_thr','min_grid_new','grid_gain_new','strong_edge_thr',
    'uni_dir_intplt_thr_new','cdcr_adj_factor','smooth_area_thr','readblue_high_sat_thr',
    'weight_control_bypass','grid_dir_weight_t1','grid_dir_weight_t2','round_diff_03_thr',
    'low_lux_03_thr','round_diff_12_thr','low_lux_12_thr']
result={'converter_file':p.name,'sha256':hashlib.sha256(data).hexdigest(),
    'function':'_pm_cfa_convert_param','address':hex(fn),'models':{}}
for name in ('ov13b10_179','gc02m3_117'):
    folder=root/'stock/reference/vendor/firmware'/name/'com'
    cfa=(folder/'CFAI_20569.bin').read_bytes()
    # The factory block has a 0x9c-byte header followed by 36-byte levels.
    assert len(cfa)==264 and struct.unpack_from('<I',cfa,8)[0]==20569
    uc=Uc(UC_ARCH_ARM64,UC_MODE_ARM);uc.mem_map(0,0x1000000)
    for seg in elf.iter_segments():
        if seg['p_type']=='PT_LOAD':uc.mem_write(seg['p_vaddr'],seg.data())
    uc.mem_write(0x700000+0xc0,struct.pack('<Q',0x710000));uc.mem_write(0x710000,cfa[0x9c:])
    uc.reg_write(UC_ARM64_REG_X0,0x700000);uc.reg_write(UC_ARM64_REG_X1,0)
    uc.reg_write(UC_ARM64_REG_X30,0xa00000);uc.reg_write(UC_ARM64_REG_SP,0x900000)
    uc.emu_start(fn,0xa00000,count=1000)
    values=dict(zip(fields,struct.unpack('<16I',uc.mem_read(0x700000,64))))
    blc=(folder/'BLC_16386.bin').read_bytes();black=struct.unpack_from('<4H',blc,0xa8)
    cce=(folder/'CCE_16407.bin').read_bytes()
    coefficients=(77,150,29,-43,-85,128,128,-107,-21)
    assert struct.pack('<9h3h',*coefficients,0,0,0) in cce
    result['models'][name]={'cfa_level0':values,'black_level_14bit':black,
        'cce_normal_matrix':coefficients,'hashes':{
            n:hashlib.sha256((folder/n).read_bytes()).hexdigest()
            for n in ('CFAI_20569.bin','BLC_16386.bin','CCE_16407.bin')}}
out=root/'output/r5/isp-parameter-provenance.json'
out.write_text(json.dumps(result,indent=2)+'\n');print(out)
