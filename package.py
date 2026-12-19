"""Produce a new regular-file Q20 image from the verified 0.2.15 base."""
import argparse, hashlib, json, shutil, stat, zipfile
from pathlib import Path
from dissect.btrfs import Btrfs
from dissect.util.stream import RangeStream
from build import GAMES, PUZZLES, PUZZLE_SHA
from image_guest import PRELUDE, run
from verify_startup import verify

BASE = 'e5598b7acb788da4cdd8a480571e16eb583cf8c01f9740d05d85155c72665b96'
START = 542720 * 512
SIZE = 1048576 * 512
NAME = 'Rumo-Micro-Q20-0.2.16'

def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()

def content(f):
    return Btrfs(RangeStream(f,START,SIZE))

def read(fs,name):
    return fs.get('/RumoMicro/'+name).open().read()

def metadata(base,folder):
    with base.open('rb') as f:
        fs=content(f)
        text=read(fs,'README.md').decode().replace('\r\n','\n')
        provenance=json.loads(read(fs,'content-provenance.json'))
    text=text.replace('0.2.15-system-test','0.2.16').replace('0.2.15 —','0.2.16 —')
    text=text.replace('содержит 27 игр','содержит 57 игр')
    text=text.replace('Сохранённый процент\nвосстанавливается из state/battery-q20.dat.',
                      'После включения используется свежий замер.')
    text=text.replace('У каждой игры подготовлены четыре значка.', 'У новых головоломок отдельные значки 32×32.')
    text=text[:text.index('## Пакет приложения')] + text[text.index('## Управление Micro'):]
    note="""## Новое в 0.2.16

В «Игры и порты» добавлены 30 игр из Simon Tatham’s Portable Puzzle Collection.
Крестовина перемещает курсор. A и B выполняют действия, X отменяет ход,
Y повторяет. L и R служат модификаторами стрелок. START открывает подсказку
и меню партии. SELECT сохраняет партию в каталоге игры и выходит.

Молния означает подтверждение зарядки от драйвера. Вилка означает активное
подключение USB либо внешнее питание. Стрелка вверх означает только устойчивый
рост напряжения. Q20 может не распознать адаптер без передачи данных.
"""
    (folder/'README.md').write_text(text.replace('\n\n','\n\n'+note+'\n',1),encoding='utf8')
    provenance['puzzles']={'source':PUZZLES,'archive_sha256':PUZZLE_SHA,
                            'license':'licenses/Simon-Tatham-Puzzles.txt',
                            'url':'https://www.chiark.greenend.org.uk/~sgtatham/puzzles/',
                            'entries':[{'id':'puzzle-'+g[0],'title':g[1]} for g in GAMES]}
    (folder/'content-provenance.json').write_text(json.dumps(provenance,ensure_ascii=False,indent=2)+'\n',encoding='utf8')

def assemble(work,base,image):
    assert not image.exists() and base.is_file() and base.stat().st_size==START+SIZE and digest(base)==BASE
    folder=work/'overlay'
    metadata(base,folder)
    paths=['rumo-micro','README.md','content-provenance.json','licenses/Simon-Tatham-Puzzles.txt','engines/rumo-puzzles']
    for name,*_ in GAMES:
        paths.extend('ports/puzzle-'+name+'/'+file for file in ('game.ini','play.sh','icon.png'))
    files={'bundle':(stat.S_IFDIR|0o755,b'')}
    for name in paths:
        p=folder/name
        for parent in Path('bundle/'+name).parents:
            if str(parent)!='.': files[parent.as_posix()]=(stat.S_IFDIR|0o755,b'')
        mode=0o755 if p.name in ('rumo-micro','rumo-puzzles','play.sh') else 0o644
        files['bundle/'+name]=(stat.S_IFREG|mode,p.read_bytes())
    script=PRELUDE+'''set -e
trap 'echo RUMO_PACK_EXIT:$?; poweroff -f' EXIT
modprobe btrfs
mkdir /m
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
    log=run(work,script,[(image,True)],'pack',180,files)
    print(log,flush=True)
    assert 'RUMO_PACK_EXIT:0' in log and 'RUMO_PACK_OK' in log and 'no error found' in log
    with base.open('rb') as before, image.open('rb') as after:
        for i in range(0,START,1048576):
            size=min(START-i,1048576)
            assert before.read(size)==after.read(size)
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
    print('PASS: overlay, original entries, boot, root, QuickNES and PicoDrive',flush=True)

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
        z.write(work/'overlay/README.md','README.md')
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
