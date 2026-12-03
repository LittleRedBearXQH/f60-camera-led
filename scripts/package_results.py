#!/usr/bin/env python3
"""Package verified offline candidates; never contacts or installs on the phone."""
from pathlib import Path
from elftools.elf.elffile import ELFFile
import hashlib,json,re,shutil,subprocess,tarfile,io
work=Path('/work');out=work/'output'
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def run(*args):return subprocess.check_output(args,text=True).strip()
for name in ('kernel-build','modules-final'):
    if (work/'logs'/f'{name}.exit').read_text().strip()!='0':raise RuntimeError(name+' did not pass')
skip={'CONFIG_CC_VERSION_TEXT','CONFIG_CLANG_VERSION','CONFIG_LLD_VERSION','CONFIG_GCC_VERSION','CONFIG_AS_VERSION','CONFIG_LD_VERSION','CONFIG_PAHOLE_VERSION'}
def config(p):return sorted(l for l in p.read_text().splitlines() if re.match(r'CONFIG_\w+=',l) and l.split('=',1)[0] not in skip)
assert config(work/'input/running-56.config')==config(work/'build/kernel/.config')
normalized_hash=hashlib.sha256(('\n'.join(config(work/'build/kernel/.config'))+'\n').encode()).hexdigest()

symvers=[work/'build/kernel/Module.symvers',work/'src/f60-camera/sensor/Module.symvers',
         work/'build/vendor-flash/Module.symvers',work/'src/f60-camera/core/Module.symvers',
         work/'src/f60-flash/Module.symvers',work/'src/f60-camsys-pd/Module.symvers']
exports={}
for p in symvers:
    for line in p.read_text().splitlines():
        fields=line.split()
        if len(fields)>=4:exports[fields[1]]={'provider':fields[2],'type':fields[3]}
modules={}
for p in sorted((out/'modules').glob('*.ko')):
    with p.open('rb') as f:
        elf=ELFFile(f)
        assert elf['e_machine']=='EM_AARCH64'
        assert not any(s.name.startswith('.debug') or s.name in ('.BTF','.BTF.ext') for s in elf.iter_sections())
        undefined=sorted(s.name for s in elf.get_section_by_name('.symtab').iter_symbols() if s['st_shndx']=='SHN_UNDEF' and s.name)
    missing=[s for s in undefined if s not in exports]
    assert not missing,(p.name,missing)
    vermagic=run('modinfo','-F','vermagic',str(p))
    assert vermagic.split()[0]=='6.18.54-changxing60-bringup4'
    modules[p.name]={'sha256':sha(p),'bytes':p.stat().st_size,'vermagic':vermagic,
                     'depends':run('modinfo','-F','depends',str(p)),
                     'undefined_symbols_resolved':len(undefined),
                     'symbol_providers':{s:exports[s]['provider'] for s in undefined}}
assert len(modules)==5
(out/'module-validation.json').write_text(json.dumps(modules,indent=2)+'\n')

provenance={'date':'2026-12-03','stage':'offline experimental candidate',
 'target':{'address':'192.168.14.173','release':'6.18.54-changxing60-bringup4','build':'#56 2026-11-30',
           'raw_config_sha256':sha(work/'input/running-56.config'),
           'running_vmlinux_btf_sha256':sha(work/'input/running-vmlinux.btf'),
           'running_iommu_btf_sha256':sha(work/'input/running-unisoc-iommu.btf'),
           'firmware_source_dirty':True},
 'sources':{name:run('git','-C',str(work/'src'/name),'rev-parse','HEAD') for name in ('linux','board','vendor-t','camera-6.18','bsp')},
 'compiler':run('clang-18','--version').splitlines()[0],
 'effective_config_sha256':normalized_hash,'effective_config_matches_target':True,
 'full_kernel_build_exit':0,'external_modules_build_exit':0,
 'kernel_symvers_sha256':sha(work/'build/kernel/Module.symvers'),
 'vmlinux_sha256':sha(work/'build/kernel/vmlinux'),
 'native_binary_sha256':sha(out/'f60-camera-test'),
 'factory_input_sha256':{'selected_reference_tar':sha(work/'input/camera-led-stock-reference.tar.gz'),
                         'vendor_dlkm_image':sha(work/'input/vendor_dlkm_a.img')},
 'hardware_tested':False,'installed_on_target':False,'full_android_hal_ported':False,
 'native_raw_capture_hardware_tested':False,
 'abi_check_scope':'17 structure storage comparisons + 3 private IOMMU layout/prefix comparisons; see abi/',
 'limitations':['This is not proof of functioning capture, calibrated LED current, or complete kernel binary ABI identity.',
                'The factory firmware records source_dirty=true.',
                'Android HAL, ISP algorithms, AE/AWB/AF, JPEG/video and V4L2 integration remain incomplete.']}
(out/'provenance.json').write_text(json.dumps(provenance,indent=2)+'\n')
for name in ('README-测试说明.md','ANALYSIS-移植记录.md'):
    shutil.copyfile(work/'scripts'/name,out/name)
logs=out/'build-records';logs.mkdir(exist_ok=True)
log=(work/'logs/kernel-build.log').read_text(errors='replace')
marker="make: Entering directory '/work/src/linux'"
start=log.rfind(marker)
(logs/'kernel-build.final.log').write_text(log[start:] if start>=0 else log)
shutil.copyfile(work/'logs/modules-final.log',logs/'modules-final.log')
(logs/'packages.txt').write_text(run('dpkg-query','-W','-f=${Package}\t${Version}\n')+'\n')
shutil.copyfile(work/'input/running-56.config',logs/'target.config')
shutil.copyfile(work/'build/kernel/.config',logs/'compiled.config')

# Include new source additions explicitly; do not add generated object files.
camera=work/'src/f60-camera'
new=['f60_compat.h','sensor/cam_mm_clocks.c','sensor/cam_mm_clocks.h',
     'core/isp2.6/inc/cam_system_buffer.h','core/isp2.6/inc/f60_buffer_compat.h',
     'core/isp2.6/src/cam_system_buffer.c']
subprocess.run(['git','-C',str(camera),'add','-N','--',*new],check=True)
(out/'camera-5.4-to-6.18.patch').write_bytes(subprocess.check_output(['git','-C',str(camera),'diff','--binary']))

def add_file(tar,p,arcname):
    data=p.read_bytes();info=tarfile.TarInfo(str(arcname));info.size=len(data)
    info.mode=0o755 if p.suffix=='.sh' or p.name=='f60-camera-test' else 0o644
    info.mtime=0;tar.addfile(info,io.BytesIO(data))
with tarfile.open(out/'f60-camera-led-sources.tar.gz','w:gz') as tar:
    for name in ('f60-camera','f60-flash','f60-camsys-pd','f60-camera-tools'):
        root=work/'src'/name
        for p in sorted(root.rglob('*')):
            if not p.is_file() or '.git' in p.relative_to(root).parts:continue
            if p.suffix not in ('.c','.h','.py','.sh','.md','.json') and p.name not in ('Makefile','Kbuild','Kconfig','LICENSE'):continue
            if p.name.endswith('.mod.c'):continue
            add_file(tar,p,Path('src')/name/p.relative_to(root))
    for p in sorted((work/'scripts').iterdir()):
        if p.is_file() and (p.suffix in ('.py','.sh','.md') or p.name=='Dockerfile'):
            add_file(tar,p,Path('scripts')/p.name)
    add_file(tar,work/'input/running-56.config','input/running-56.config')
    add_file(tar,out/'camera-5.4-to-6.18.patch','camera-5.4-to-6.18.patch')
    add_file(tar,out/'provenance.json','provenance.json')

package=out/'candidate-package';(package/'modules').mkdir(parents=True,exist_ok=True)
(package/'bin').mkdir(exist_ok=True);(package/'tools').mkdir(exist_ok=True)
for p in (out/'modules').glob('*.ko'):shutil.copyfile(p,package/'modules'/p.name)
shutil.copyfile(out/'f60-camera-test',package/'bin/f60-camera-test')
for name in ('README-测试说明.md','ANALYSIS-移植记录.md','provenance.json','module-validation.json'):
    shutil.copyfile(out/name,package/name)
(package/'abi').mkdir(exist_ok=True)
for name in ('layout-comparison.json','private-iommu-comparison.json'):
    shutil.copyfile(out/'abi'/name,package/'abi'/name)
(package/'analysis').mkdir(exist_ok=True)
for name in ('flash-traces.json','flash-validation.json','android-userspace-dependencies.json'):
    shutil.copyfile(out/name,package/'analysis'/name)
for p in (out/'sensor-analysis').glob('*.json'):
    shutil.copyfile(p,package/'analysis'/p.name)
shutil.copyfile(work/'scripts/check-target.sh',package/'check-target.sh')
shutil.copyfile(work/'scripts/raw_to_pgm.py',package/'tools/raw_to_pgm.py')
lines=[sha(p)+'  '+str(p.relative_to(package)) for p in sorted(package.rglob('*')) if p.is_file() and p.name!='SHA256SUMS']
(package/'SHA256SUMS').write_text('\n'.join(lines)+'\n')
with tarfile.open(out/'f60-camera-led-candidate.tar.gz','w:gz') as tar:
    for p in sorted(package.rglob('*')):
        if p.is_file():add_file(tar,p,p.relative_to(package))
print(json.dumps({'modules':{name:{k:v[k] for k in ('bytes','vermagic','depends','undefined_symbols_resolved')} for name,v in modules.items()},
                  'candidate_sha256':sha(out/'f60-camera-led-candidate.tar.gz'),
                  'sources_sha256':sha(out/'f60-camera-led-sources.tar.gz')},indent=2))
