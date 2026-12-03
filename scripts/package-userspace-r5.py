#!/usr/bin/env python3
"""Package only the native tools/docs; never includes private captures."""
from pathlib import Path
import gzip,hashlib,io,tarfile,json
repo=Path(__file__).resolve().parents[1];release=repo/'releases/r5'
files={'f60-camera-isp-test':repo/'validation/r4/f60-camera-isp-test',
       'f60-camera-test':repo/'validation/r4/f60-camera-test-current',
       'libjpeg-turbo-copyright.txt':repo/'releases/r4/libjpeg-turbo-copyright.txt'}
files.update({p.name:p for p in release.iterdir() if p.suffix in ('.md','.json')})
validation=json.loads((release/'hardware-validation.json').read_text(encoding='utf-8'))
for name,key in [('f60-camera-isp-test','hardware_isp_binary_sha256'),('f60-camera-test','raw_fallback_binary_sha256')]:
    assert hashlib.sha256(files[name].read_bytes()).hexdigest()==validation[key], 'Validate the rebuilt binary before packaging'
checksums=''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+name+'\n' for name,p in sorted(files.items()))
with (release/'f60-camera-tools-r5.tar.gz').open('wb') as output:
    with gzip.GzipFile(fileobj=output,mode='wb',mtime=0) as zipped:
        with tarfile.open(fileobj=zipped,mode='w') as archive:
            entries={name:p.read_bytes() for name,p in files.items()}
            entries['SHA256SUMS']=checksums.encode()
            for name,data in sorted(entries.items()):
                info=tarfile.TarInfo('f60-camera-r5/'+name);info.size=len(data)
                info.mode=0o700 if name.startswith('f60-camera-') else 0o600
                archive.addfile(info,io.BytesIO(data))
lines=''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+p.name+'\n'
    for p in sorted(release.iterdir()) if p.is_file() and p.name!='SHA256SUMS')
(release/'SHA256SUMS').write_text(lines,encoding='utf-8',newline='\n')
print(release/'f60-camera-tools-r5.tar.gz')
