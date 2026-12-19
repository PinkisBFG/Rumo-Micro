"""Build the Q20 overlay. All downloaded input files are verified before compilation."""
from pathlib import Path
import argparse, csv, hashlib, io, json, os, re, shutil, subprocess, tarfile, urllib.request
from PIL import Image

HERE = Path(__file__).resolve().parent
SRC = HERE / 'src' if (HERE / 'src').is_dir() else HERE
VERSION = next(line.split('"')[1] for line in (SRC/'micro.h').read_text().splitlines()
               if line.startswith('#define RM_VERSION '))
PUZZLES = 'puzzles-20261129.8291b01'
PUZZLE_SHA = '6692bd2f089c92a7fa912c5c6de32a595d20eafe422cc130f027c0349192b7e1'
STB_SHA = 'deb4f18c9ca21b751a1323019031c94c0bf5ca1d2929ef5913cc56f00aab6e91'
GAMES = list(csv.reader((HERE/'games.tsv').read_text(encoding='utf8').splitlines(), delimiter='\t'))

def fetch(path, url, sha):
    if not path.exists():
        with urllib.request.urlopen(url,timeout=120) as r:
            data=r.read()
        if hashlib.sha256(data).hexdigest()!=sha:
            raise ValueError(f'Unexpected download for {path.name}. Use the pinned archive.')
        path.write_bytes(data)
    if hashlib.sha256(path.read_bytes()).hexdigest()!=sha:
        raise ValueError(f'Wrong digest for {path}')

def icon(path, target):
    # The upstream collection supplies original per-game icons at native size.
    text=path.read_text(encoding='ascii')
    block=next(b for b in text.split('/* XPM */') if '"32 32 ' in b)
    rows=re.findall(r'^"(.*?)"',block, re.M)
    w,h,n,k=map(int,rows[0].split())
    colors={}
    for line in rows[1:n+1]:
        val=line[k:].split()[-1]
        colors[line[:k]]=tuple(bytes.fromhex(val[1:]))+(255,) if val.startswith('#') else (0,0,0,0)
    pixels=[colors[row[x:x+k]] for row in rows[n+1:n+1+h] for x in range(0,len(row),k)]
    assert len(pixels)==32*32 and all(len(p)==4 for p in pixels)
    pic=Image.new('RGBA',(w,h))
    pic.putdata(pixels)
    pic.save(target)

def prepare(work):
    fetch(work/'stb_image.h','https://raw.githubusercontent.com/nothings/stb/9600522de53973336fa033a289858a4354cbb04c/stb_image.h',STB_SHA)
    fetch(work/'puzzles.tar.gz','https://www.chiark.greenend.org.uk/~sgtatham/puzzles/puzzles.tar.gz',PUZZLE_SHA)
    upstream=work/'upstream'/PUZZLES
    if not upstream.exists():
        with tarfile.open(work/'puzzles.tar.gz') as ar:
            ar.extractall(work/'upstream',filter='data')
    overlay=work/'overlay'
    (overlay/'engines').mkdir(parents=True,exist_ok=True)
    (overlay/'licenses').mkdir(exist_ok=True)
    shutil.copyfile(upstream/'LICENCE',overlay/'licenses'/'Simon-Tatham-Puzzles.txt')
    (work/'generated-games.h').write_text(''.join(f'GAME({row[0]})\n' for row in GAMES))
    (work/'hints.h').write_text(''.join(json.dumps([en,ru],ensure_ascii=False).replace('[','{').replace(']','}')+',\n'
                                      for name,title,en,ru in GAMES),encoding='utf8')
    for name,title,en,ru in GAMES:
        assert re.fullmatch('[a-z]+',name)
        folder=overlay/'ports'/('puzzle-'+name)
        folder.mkdir(parents=True,exist_ok=True)
        (folder/'game.ini').write_text(f'format=1\ntitle={title}\nexecutable=play.sh\nworkdir=.\ndescription={en}\ncontrols=D-pad, A/B. X/Y undo/redo. START menu. SELECT save and exit.\n',encoding='utf8',newline='\n')
        (folder/'play.sh').write_text(f'#!/bin/sh\nexec ../../engines/rumo-puzzles {name}\n',newline='\n')
        icon(upstream/'icons'/(name+'-icon.c'),folder/'icon.png')
    return upstream,overlay

def build(work,zig):
    work.mkdir(parents=True,exist_ok=True)
    upstream,overlay=prepare(work)
    cc=[zig,'cc','-static','-Os','-s','-I',work,'-I',SRC]
    arm=['-target','arm-linux-musleabi','-mcpu=arm926ej_s']
    x86=['-target','x86_64-linux-musl']
    common=[SRC/(n+'.c') for n in ('model','render','battery','ports')]
    for target,main,out in [(arm,'platform',overlay/'rumo-micro'),
                            (arm,'platform_test',work/'platform-test-arm'),
                            (x86,'platform_test',work/'platform-test-x86')]:
        subprocess.run(cc+target+common+[SRC/(main+'.c'),'-o',out],check=True)
    modules='combi divvy draw-poly drawing dsf findloop grid hat spectre penrose penrose-legacy latin laydomino loopgen malloc matching midend misc random sort tdq tree234 version list'.split()
    files=[upstream/(n+'.c') for n in modules+[g[0] for g in GAMES]]
    subprocess.run(cc+arm+['-I',upstream,'-DCOMBINED','-DNDEBUG',*files,*common,SRC/'puzzles_q20.c','-o',overlay/'engines'/'rumo-puzzles'],check=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('work', type=Path)
    parser.add_argument('--zig',default='zig')
    opt=parser.parse_args()
    build(opt.work.resolve(),opt.zig)
