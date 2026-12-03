#!/usr/bin/env python3
"""Package the hardware-tested camera revision without replacing old artifacts."""
from pathlib import Path
import hashlib,io,json,shutil,subprocess,tarfile
from elftools.elf.elffile import ELFFile
w=Path('/work');out=w/'output/fix-20261203';package=out/'manual-package'
assert (w/'logs/fix-r3.exit').read_text().strip()=='0'
for folder in ['modules','bin','tools']:(package/folder).mkdir(parents=True,exist_ok=True)
for name in ['f60_camsys_pd','sprd_sensor','sprd_flash_drv']:
    shutil.copyfile(w/f'output/modules/{name}.ko',package/f'modules/{name}.ko')
shutil.copyfile(out/'sprd_camera-r3.ko',package/'modules/sprd_camera.ko')
shutil.copyfile(out/'test-v8',package/'bin/f60-camera-test')
shutil.copyfile(w/'scripts/raw_to_pgm.py',package/'tools/raw_to_pgm.py')
shutil.copyfile(w/'scripts/check-target.sh',package/'check-target.sh')
for name in ['load.sh','unload.sh','README.md']:shutil.copyfile(out/name,package/name)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
exports=set()
for p in [w/'build/kernel/Module.symvers',w/'src/f60-camera/sensor/Module.symvers',w/'build/vendor-flash/Module.symvers',w/'src/f60-camera/core/Module.symvers']:
    exports.update(line.split()[1] for line in p.read_text().splitlines())
validation={}
for p in sorted((package/'modules').glob('*.ko')):
    with p.open('rb') as f:
        e=ELFFile(f);assert e['e_machine']=='EM_AARCH64'
        assert not any(s.name.startswith('.debug') or s.name in ['.BTF','.BTF.ext'] for s in e.iter_sections())
        undef={s.name for s in e.get_section_by_name('.symtab').iter_symbols() if s.name and s['st_shndx']=='SHN_UNDEF'}
    assert not undef-exports,(p,undef-exports)
    vermagic=subprocess.check_output(['modinfo','-F','vermagic',str(p)],text=True).strip()
    assert vermagic=='6.18.54-changxing60-bringup4 SMP mod_unload aarch64'
    validation[p.name]=dict(sha256=sha(p),bytes=p.stat().st_size,vermagic=vermagic,resolved_imports=len(undef))
(package/'module-validation.json').write_text(json.dumps(validation,indent=2)+'\n')
manifest=dict(date='2026-12-03',revision='r3',target='6.18.54-changxing60-bringup4 #56',
    hardware_tested=True,front=dict(model='GC02M3',width=1600,height=1200,scene_visually_confirmed=True),
    rear=dict(model='OV13B10',width=1920,height=1080,raw_dma_confirmed=True,sensor_generated_bars_confirmed=True,scene_visually_confirmed=True),
    raw_format='RAW10 in little-endian 16-bit words',unread_frame_leak_fixed=True,
    camera_dmabufs_remaining_after_final_test=0,all_four_modules_unloaded=True,
    android_hal_v4l2_isp_ae_awb_af_jpeg_video_complete=False,autoload_configured=False,
    tool_sha256=sha(package/'bin/f60-camera-test'))
(package/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
(package/'SHA256SUMS').write_text(''.join(f'{sha(p)}  {p.relative_to(package).as_posix()}\n' for p in sorted(package.rglob('*')) if p.is_file() and p.name!='SHA256SUMS'))
for p in package.rglob('*'):
    if p.is_file():p.chmod(0o755 if p.suffix=='.sh' or p.name=='f60-camera-test' else 0o644)
def add(t,p,name):
    data=p.read_bytes();i=tarfile.TarInfo(str(name));i.size=len(data);i.mode=p.stat().st_mode&0o777;i.mtime=0;t.addfile(i,io.BytesIO(data))
with tarfile.open(out/'f60-camera-r3.tar.gz','w:gz') as t:
    for p in sorted(package.rglob('*')):
        if p.is_file():add(t,p,p.relative_to(package))
patch=subprocess.check_output(['git','-C',str(w/'src/f60-camera'),'diff','--binary'])
(out/'camera-r3.patch').write_bytes(patch)
with tarfile.open(out/'f60-camera-r3-sources.tar.gz','w:gz') as t:
    for name in ['f60-camera','f60-camera-tools','f60-camsys-pd']:
        root=w/'src'/name
        for p in sorted(root.rglob('*')):
            if not p.is_file() or '.git' in p.relative_to(root).parts or p.name.endswith('.mod.c'):continue
            if p.suffix in ['.c','.h','.sh','.md','.py'] or p.name in ['Kbuild','Makefile','Kconfig','LICENSE']:add(t,p,Path('src')/name/p.relative_to(root))
    for name in ['package_fix.py','load.sh','unload.sh','README.md','camera-r3.patch']:add(t,out/name,Path('revision')/name)
    add(t,w/'input/running-56.config','input/running-56.config')
print(json.dumps({'modules':validation,'artifacts':{p.name:sha(p) for p in out.glob('f60-camera-r3*.tar.gz')}},indent=2))
