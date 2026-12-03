#!/usr/bin/env python3
"""Record Android ELF dependencies and the preserved tuning set."""
import io,json,hashlib
from pathlib import Path
from elftools.elf.elffile import ELFFile
root=Path('/work/stock/reference')
files={}
for directory in (root/'odm/lib64',root/'vendor/lib64'):
    for path in directory.rglob('*'):
        if not path.is_file():continue
        data=path.read_bytes()
        if data[:4]!=b'\x7fELF':continue
        elf=ELFFile(io.BytesIO(data))
        dynamic=elf.get_section_by_name('.dynamic')
        needed=[tag.needed for tag in dynamic.iter_tags('DT_NEEDED')] if dynamic else []
        files[str(path.relative_to(root))]={'sha256':hashlib.sha256(data).hexdigest(),'needed':needed}
byname={Path(path).name:path for path in files}
start='odm/lib64/hw/camera.ums9620.so'
seen=set();missing=set();pending=[start]
while pending:
    path=pending.pop()
    if path in seen:continue
    seen.add(path)
    for name in files[path]['needed']:
        if name in byname:pending.append(byname[name])
        else:missing.add(name)
tuning={}
for directory in ('ov13b10_179','sc520cs_186','gc02m3_117'):
    paths=[p for p in (root/'vendor/firmware'/directory).rglob('*') if p.is_file()]
    tuning[directory]={'files':len(paths),'bytes':sum(p.stat().st_size for p in paths)}
out={'android_hal':start,'reachable_elfs':len(seen),'missing_from_selected_reference':sorted(missing),
     'tuning':tuning,'libraries':{p:files[p] for p in sorted(seen)},
     'native_path':'f60-camera-test -> sprd_sensor + sprd_camera_heap + sprd_image; no dlopen of Android libraries',
     'limits':['The original HAL and ISP algorithms are Bionic/Android components and are not a native OpenWrt pipeline.',
               'The candidate port only accepts buffers exported by sprd_camera_heap.',
               'Native capture is an untested RAW10 path; ISP tuning, AF, AE/AWB and JPEG integration are not complete.']}
Path('/work/output/android-userspace-dependencies.json').write_text(json.dumps(out,indent=2)+'\n')
print(json.dumps({k:out[k] for k in ('reachable_elfs','missing_from_selected_reference','tuning')},indent=2))
