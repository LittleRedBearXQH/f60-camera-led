#!/usr/bin/env python3
"""Convert recovered vendor operations to native test-client input tables."""
from pathlib import Path
import json,struct
root=Path('/work/output/sensor-analysis')
dest=Path('/work/src/f60-camera-tools');dest.mkdir(exist_ok=True)
lines=['/* Generated from original sensor .so files; provenance in JSON. */']
models=[]
mapping={'hw_sensor_set_reset_level':'SENSOR_IO_RST_LEVEL','hw_sensor_set_mclk':'SENSOR_IO_SET_MCLK',
         'hw_sensor_set_avdd_val':'SENSOR_IO_SET_AVDD','hw_sensor_set_iovdd_val':'SENSOR_IO_SET_IOVDD',
         'hw_sensor_set_dvdd_val':'SENSOR_IO_SET_DVDD','hw_sensor_power_down':'SENSOR_IO_PD',
         'hw_sensor_set_mipi_level':'SENSOR_IO_SET_MIPI_SWITCH'}
for name in ('ov13b10','sc520cs','gc02m3'):
    path=next(root.glob('libsensor_'+name+'*p720*.json'))
    data=json.loads(path.read_text())
    em=data['emulation']
    def get(suffix,on=0):
        v=next(v for k,v in em.items() if k.endswith(suffix+':'+str(on)))
        assert 'error' not in v and v['return']==0,(name,suffix,v)
        return v['trace']
    for kind,suffix,on in [('on','_drv_power_on',1),('off','_drv_power_on',0),('stream_on','_drv_stream_on',0),('stream_off','_drv_stream_off',0)]:
        lines.append(f'static const struct sensor_op {name}_{kind}[] = {{')
        for row in get(suffix,on):
            fn=row['function']
            if fn=='usleep':lines.append(' {0, %d, 0},'%row['microseconds'])
            elif fn=='hw_sensor_write_reg':lines.append(' {SENSOR_IO_I2C_WRITE, %d, %d},'%tuple(row['args']))
            elif fn=='hw_sensor_read_reg':continue
            else:lines.append(' {%s, %d, 0},'%(mapping[fn],row['args'][0]))
        lines.append('};')
    lines.append(f'static const struct sensor_reg_tag {name}_ids[] = {{')
    for row in get('_drv_identify'):
        if row['function']=='hw_sensor_read_reg':lines.append(' {%d, %d},'%(row['args'][0],row['mock_result']))
    lines.append('};')
    for mode in data['tables']:
        if mode['count']:
            lines.append(f'static const struct sensor_reg_tag {name}_regs_{mode["index"]}[] = {{')
            lines.extend(' {0x%x, 0x%x},'%tuple(reg) for reg in mode['registers'])
            lines.append('};')
    lines.append(f'static const struct sensor_mode {name}_modes[] = {{')
    for mode in data['tables']:
        idx=mode['index'];trim=bytes(data['trim_bytes']);base=4+idx*28
        width,height=struct.unpack_from('<HH',trim,base+4)
        line_time,bps,frame_lines=struct.unpack_from('<III',trim,base+8)
        assert not width or (width,height)==(mode['width'],mode['height'])
        ptr=f'{name}_regs_{idx}' if mode['count'] else 'NULL'
        lines.append(' {%d, %d, %d, %d, %d, %d, %s, %d},'%(idx,width,height,bps,line_time,frame_lines,ptr,mode['count']))
    lines.append('};')
    cfg=bytes(data['module_cfg']);slot=1 if name=='gc02m3' else 0
    lanes,bpp=struct.unpack_from('<II',cfg,60)
    phy=2 if slot==1 else 3
    models.append(f' {{"{name}", {slot}, {cfg[0]}, {cfg[3]&3}, {lanes}, {bpp}, {phy}, '+
                  f'{name}_on, ARRAY_SIZE({name}_on), {name}_off, ARRAY_SIZE({name}_off), '+
                  f'{name}_stream_on, ARRAY_SIZE({name}_stream_on), {name}_stream_off, ARRAY_SIZE({name}_stream_off), '+
                  f'{name}_ids, ARRAY_SIZE({name}_ids), {name}_modes, ARRAY_SIZE({name}_modes)}}')
lines.append('static const struct sensor_model models[] = {\n'+',\n'.join(models)+'\n};')
(dest/'stock_sensor_tables.h').write_text('\n'.join(lines)+'\n')
print('Generated native tables:',dest/'stock_sensor_tables.h')
