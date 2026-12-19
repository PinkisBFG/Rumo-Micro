"""Build the Q20 release image from a verified system image file."""
import argparse, hashlib, json, shutil, stat, zipfile
from pathlib import Path
from dissect.btrfs import Btrfs
from dissect.util.stream import RangeStream
from build import GAMES, HERE, VERSION, PUZZLES, PUZZLE_SHA
from image_guest import PRELUDE, run
from verify_startup import verify

BASE = 'e5598b7acb788da4cdd8a480571e16eb583cf8c01f9740d05d85155c72665b96'
START = 542720 * 512
SIZE = 1048576 * 512
NAME = 'Rumo-Micro-Q20-' + VERSION
DOCS = ['README.md','GAMES.md','BUILD.md','LICENSE','luma.png','chicago.png','nitro.png','aero.png']
ROOT_START, ROOT_SIZE = 18432 * 512, 393216 * 512
BOOT_NOTE = b'Rumo Micro 0.2.15 / Powkiddy Q20 Mini / source attribution: RumoMicro/licenses\n'
BOOT_RELEASE = BOOT_NOTE.replace(b'0.2.15', VERSION.encode()).rstrip() + b'\r\n'


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()

def content(f):
    return Btrfs(RangeStream(f,START,SIZE))

def read(fs,name):
    return fs.get('/RumoMicro/'+name).open().read()

def system_files(base):
    with base.open('rb') as f:
        root=Btrfs(RangeStream(f,ROOT_START,ROOT_SIZE))
        files={}
        for name in ('issue','os-release'):
            raw=root.get('/etc/'+name).open().read()
            assert b'Rumo Micro 0.2.15' in raw
            files[name]=raw.replace(b'0.2.15', VERSION.encode())
        return files

def metadata(base,folder):
    with base.open('rb') as f:
        provenance=json.loads(read(content(f),'content-provenance.json'))
    for name in DOCS:
        shutil.copyfile(HERE/name,folder/name)
    provenance['release']=VERSION
    provenance['puzzles']={'source':PUZZLES,'archive_sha256':PUZZLE_SHA,
                            'license':'licenses/Simon-Tatham-Puzzles.txt',
                            'url':'https://www.chiark.greenend.org.uk/~sgtatham/puzzles/',
                            'entries':[{'id':'puzzle-'+g[0],'title':g[1]} for g in GAMES]}
    (folder/'content-provenance.json').write_text(json.dumps(provenance,ensure_ascii=False,indent=2)+'\n',encoding='utf8')

def assemble(work,base,image):
    assert not image.exists() and base.is_file() and base.stat().st_size==START+SIZE and digest(base)==BASE
    folder=work/'overlay'
    metadata(base,folder)
    paths=DOCS+['rumo-micro','content-provenance.json','licenses/Simon-Tatham-Puzzles.txt','engines/rumo-puzzles']
    for name,*_ in GAMES:
        paths.extend('ports/puzzle-'+name+'/'+file for file in ('game.ini','play.sh','icon.png'))
    files={'bundle':(stat.S_IFDIR|0o755,b'')}
    for name in paths:
        p=folder/name
        for parent in Path('bundle/'+name).parents:
            if str(parent)!='.': files[parent.as_posix()]=(stat.S_IFDIR|0o755,b'')
        mode=0o755 if p.name in ('rumo-micro','rumo-puzzles','play.sh') else 0o644
        files['bundle/'+name]=(stat.S_IFREG|mode,p.read_bytes())
    system=system_files(base)
    for name,data in system.items():
        files[name]=(stat.S_IFREG|0o644,data)
    script=PRELUDE+'''set -e
trap 'echo RUMO_PACK_EXIT:$?; poweroff -f' EXIT
modprobe btrfs
mkdir /m /system
mount -t btrfs /dev/vda2 /system
for name in issue os-release; do
    test -f "/system/etc/$name" && test ! -L "/system/etc/$name" || exit 1
    cat "/$name" > "/system/etc/$name"
    cmp "/$name" "/system/etc/$name"
done
umount /system
btrfs check --readonly --check-data-csum /dev/vda2
mount -t btrfs /dev/vda4 /m
test -x /m/RumoMicro/rumo-micro
test ! -e /m/RumoMicro/state
cp -R /bundle/. /m/RumoMicro/
test -x /m/RumoMicro/engines/rumo-puzzles
for s in /m/RumoMicro/ports/puzzle-*/play.sh; do test -x "$s"; sh -n "$s"; done
sync
umount /m
btrfs check --readonly --check-data-csum /dev/vda4
echo RUMO_PACK_OK
'''
    shutil.copyfile(base,image)
    # The pinned FAT12 image has one fixed-size text file identifying the build.
    # Preserve its length, directory entry, allocation chain and every other byte.
    with image.open('r+b') as f:
        boot=f.read(ROOT_START)
        assert len(BOOT_NOTE)==len(BOOT_RELEASE) and boot.count(BOOT_NOTE)==1
        f.seek(boot.index(BOOT_NOTE))
        f.write(BOOT_RELEASE)
    log=run(work,script,[(image,True)],'pack',180,files)
    print(log,flush=True)
    assert 'RUMO_PACK_EXIT:0' in log and 'RUMO_PACK_OK' in log and 'no error found' in log
    with base.open('rb') as before, image.open('rb') as after:
        assert after.read(ROOT_START)==boot.replace(BOOT_NOTE,BOOT_RELEASE)
        for f in (before,after): f.seek(ROOT_START+ROOT_SIZE)
        assert before.read(START-ROOT_START-ROOT_SIZE)==after.read(START-ROOT_START-ROOT_SIZE)
        root=Btrfs(RangeStream(after,ROOT_START,ROOT_SIZE))
        for name,data in system.items():
            assert root.get('/etc/'+name).open().read()==data
        old,new=content(before),content(after)
        for path in paths:
            assert read(new,path)==(folder/path).read_bytes(),path
        for path in ['run.sh','emulators/retroarch/cores/quicknes_libretro.so',
                     'emulators/picodrive/picodrive','emulators/MD.ini','font.rmf']:
            assert read(old,path)==read(new,path),path
        for name,_ in old.get('/RumoMicro/ports').iterdir():
            if name not in ('.','..'):
                path='ports/'+name+'/game.ini'
                assert read(old,path)==read(new,path)
    print('PASS: release labels, boot files, original entries, QuickNES and PicoDrive',flush=True)

def pack(work,out):
    base=work/'Rumo-Micro-Q20-0.2.15-battery-fix.img'
    image=work/(NAME+'.img')
    assemble(work,base,image)
    verify(work,image)
    out.mkdir(exist_ok=True,parents=True)
    target=out/(image.name+'.zip')
    if target.exists(): raise FileExistsError(target)
    tmp=target.with_suffix('.partial')
    img_hash=digest(image)
    with zipfile.ZipFile(tmp,'x',zipfile.ZIP_DEFLATED,compresslevel=5) as z:
        z.write(image,image.name)
        z.writestr('SHA256SUMS.txt',img_hash+'  '+image.name+'\n')
        for name in DOCS: z.write(work/'overlay'/name,name)
    with zipfile.ZipFile(tmp) as z, z.open(image.name) as f:
        assert hashlib.file_digest(f,'sha256').hexdigest()==img_hash
        assert z.testzip() is None
    tmp.rename(target)
    (out/(NAME+'-SHA256SUMS.txt')).write_text(digest(target)+'  '+target.name+'\n'+img_hash+'  '+image.name+'\n')
    print('PASS: ZIP and image digest',img_hash,flush=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('work',type=Path)
    parser.add_argument('out',type=Path)
    opt=parser.parse_args()
    pack(opt.work.resolve(),opt.out.resolve())
