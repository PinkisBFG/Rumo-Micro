"""Fetch pinned image-build inputs. Extract QEMU without installing any host software."""
from pathlib import Path, PurePosixPath
import argparse, gzip, hashlib, io, json, stat, subprocess, tarfile, urllib.request
from image_guest import write_cpio

HERE = Path(__file__).resolve().parent


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        while data := stream.read(4 * 1024 * 1024): result.update(data)
    return result.hexdigest()


def fetch(row, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    if target.is_file() and target.stat().st_size == row['bytes'] and digest(target) == row['sha256']:
        return
    temporary = target.with_name(target.name + '.partial')
    request = urllib.request.Request(row['url'], headers={'User-Agent': 'RumoMicro-source-builder/0.2'})
    with urllib.request.urlopen(request, timeout=60) as source, temporary.open('wb') as output:
        total = 0
        while data := source.read(1024 * 1024):
            total += len(data)
            if total > row['bytes']: raise ValueError('Download exceeded pinned length')
            output.write(data)
    if total != row['bytes'] or digest(temporary) != row['sha256']:
        raise ValueError('Pinned download checksum mismatch: ' + target.name)
    temporary.replace(target)


def prepare(work, seven):
    lock = json.loads((HERE / 'image-tools.lock.json').read_text())
    tools = work / 'image-tools'; tools.mkdir(parents=True, exist_ok=True)
    for row in lock['tools']: fetch(row, tools / row['name'])
    if not (tools/'qemu/qemu-system-x86_64.exe').exists():
        subprocess.run([seven, 'x', '-y', str(tools/'qemu.exe'), '-o'+str(tools/'qemu'),
                        'qemu-system-x86_64.exe','*.dll','share/*'],check=True)
    items = {}
    for row in lock['apks']:
        target = tools / 'apk' / row['file']; fetch(row, target)
        # APK v2 is a concatenation of gzip/tar members, including signature/control archives.
        data = gzip.decompress(target.read_bytes())
        with tarfile.open(fileobj=io.BytesIO(data), mode='r:', ignore_zeros=True) as archive:
            for member in archive:
                name = member.name.rstrip('/')
                if not name or name == '.' or name.startswith('.'):
                    continue
                if name.startswith('/') or '..' in PurePosixPath(name).parts:
                    raise ValueError('Invalid APK path')
                if name=='boot/vmlinuz-virt':
                    (tools / 'kernel').write_bytes(archive.extractfile(member).read()); continue
                if name.endswith('.bin') and '/modules.' in name: continue
                if member.isdir(): body = b''; kind = stat.S_IFDIR
                elif member.issym(): body = member.linkname.encode(); kind = stat.S_IFLNK
                elif member.isfile() or member.islnk():
                    body = archive.extractfile(member).read(); kind = stat.S_IFREG
                    if name.endswith('.ko.gz'): name = name[:-3]; body = gzip.decompress(body)
                    if name.endswith('/modules.dep'): body = body.replace(b'.ko.gz', b'.ko')
                else: continue
                items[name] = (kind | member.mode, body)
    for name in list(items):
        for parent in PurePosixPath(name).parents:
            if str(parent) != '.': items.setdefault(str(parent), (stat.S_IFDIR | 0o755, b''))
    (tools / 'initramfs-extra.gz').write_bytes(gzip.compress(write_cpio(items), 1, mtime=0))
    row = lock.get('startup_verifier')
    if row:
        target = tools / 'qemu-arm.apk'; fetch(row, target)
        with tarfile.open(fileobj=io.BytesIO(gzip.decompress(target.read_bytes())), mode='r:', ignore_zeros=True) as archive:
            (work/'qemu-arm').write_bytes(archive.extractfile('usr/bin/qemu-arm').read())


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('work', type=Path)
    parser.add_argument('--seven', default='7z')
    args = parser.parse_args()
    prepare(args.work.resolve(), args.seven)

