#!/usr/bin/env python3
"""Compare named top-level field offsets against the running kernel's BTF.

This supplements matching config and modpost; it does not prove full ABI identity.
Anonymous struct_group aliases differ between pahole versions and are omitted.
"""
import json,re,subprocess
from pathlib import Path
out=Path('/work/output/abi');out.mkdir(exist_ok=True)
objects={
 'flash':'/work/src/f60-flash/f60_ump9620_torch.o',
 'pd':'/work/src/f60-camsys-pd/f60_camsys_pd.o',
 'sensor':'/work/src/f60-camera/sensor/sprd_sensor.o',
 'camera':'/work/src/f60-camera/core/sprd_camera.o'}
types={'device':'camera','platform_device':'pd','generic_pm_domain':'pd',
       'dev_pm_info':'pd','i2c_client':'sensor','i2c_driver':'sensor',
       'led_classdev':'flash','dma_buf':'camera','dma_buf_ops':'camera',
       'dma_buf_attachment':'camera','sg_table':'camera','scatterlist':'camera',
       'mutex':'camera','work_struct':'flash','delayed_work':'flash',
       'file_operations':'camera','miscdevice':'camera'}
def normalize(text):
    depth=0;members=[];size=None
    for line in text.splitlines():
        before=depth
        if before==1:
            m=re.search(r'/\*\s*(\d+)(?::\s*(\d+))?\s+(\d+)\s*\*/',line)
            decl=line.split('/*')[0].strip()
            # A named aggregate closing line retains its actual outer offset.
            if m and decl and not decl.startswith('/*'):
                if '}' not in decl and '{' not in decl:
                    members.append((re.sub(r'\s+',' ',decl),*m.groups()))
            s=re.search(r'/\* size: (\d+),',line)
            if s:size=int(s[1])
        depth+=line.split('/*')[0].count('{')-line.split('/*')[0].count('}')
    return {'size':size,'named_scalar_fields':members}
results={}
for name,obj in types.items():
    run=subprocess.run(['pahole','-F','btf','-C',name,'/work/input/running-vmlinux.btf'],capture_output=True,text=True)
    built=subprocess.run(['pahole','-F','dwarf','-C',name,objects[obj]],capture_output=True,text=True)
    (out/(name+'.running.txt')).write_text(run.stdout)
    (out/(name+'.compiled.txt')).write_text(built.stdout)
    a,b=normalize(run.stdout),normalize(built.stdout)
    # Type spellings can differ while field storage is identical; retain both views.
    def storage(x):
        return (x['size'],[(re.sub(r'.*?([A-Za-z_]\w*(?:\[[^]]+\])?)(?::\d+)?;?$',r'\1',m[0]),*m[1:]) for m in x['named_scalar_fields']])
    results[name]={'storage_match':bool(a['size'] is not None and storage(a)==storage(b)),
                   'running':a,'compiled':b}
(out/'layout-comparison.json').write_text(json.dumps(results,indent=2)+'\n')
print(json.dumps({name:v['storage_match'] for name,v in results.items()},indent=2))
private={}
for name in ('sprd_iommu_map_data','sprd_iommu_unmap_data','system_heap_buffer'):
    run=subprocess.run(['pahole','--btf_base=/work/input/running-vmlinux.btf','-F','btf','-C',name,'/work/input/running-unisoc-iommu.btf'],capture_output=True,text=True)
    built=subprocess.run(['pahole','-F','dwarf','-C',name,objects['camera']],capture_output=True,text=True)
    (out/(name+'.running.txt')).write_text(run.stdout)
    (out/(name+'.compiled.txt')).write_text(built.stdout)
    a,b=normalize(run.stdout),normalize(built.stdout)
    fields_a=storage(a)[1];fields_b=storage(b)[1]
    match=bool(a['size'] is not None and fields_a==fields_b[:len(fields_a)])
    if name!='system_heap_buffer':match=match and a['size']==b['size']
    private[name]={'storage_prefix_match':match,'running':a,'compiled':b,
                   'note':'system_heap_buffer appends private cache bookkeeping after the verified kernel-visible prefix'}
(out/'private-iommu-comparison.json').write_text(json.dumps(private,indent=2)+'\n')
print(json.dumps({name:v['storage_prefix_match'] for name,v in private.items()},indent=2))
