"""Bounded, single-CPU TCG helper for regular-file filesystem image preparation.

No installer, host driver, hardware accelerator or physical drive is used.
The helper Linux is a build tool, never part of the ARM firmware image.
"""
from pathlib import Path
import ctypes, gzip, json, os, stat, subprocess

def read_cpio(data):
    items = {}; offset = 0
    while offset + 110 <= len(data):
        if data[offset:offset + 6] != b'070701':
            raise ValueError('Expected newc initramfs')
        fields = [int(data[offset + 6 + i * 8:offset + 14 + i * 8], 16) for i in range(13)]
        size, length = fields[6], fields[11]
        name = data[offset + 110:offset + 110 + length - 1].decode()
        start = (offset + 110 + length + 3) & ~3
        if name == 'TRAILER!!!': break
        items[name] = (fields[1], data[start:start + size])
        offset = (start + size + 3) & ~3
    return items

def write_cpio(items):
    output = bytearray()
    rows = sorted(items.items(), key=lambda x: (x[0].count('/'), x[0]))
    rows.append(('TRAILER!!!', (0, b'')))
    for inode, (name, (mode, body)) in enumerate(rows, 10):
        raw = name.encode() + b'\0'
        fields = [inode, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(raw), 0]
        output.extend(b'070701' + b''.join(f'{v:08x}'.encode() for v in fields) + raw)
        output.extend(b'\0' * (-len(output) % 4))
        output.extend(body); output.extend(b'\0' * (-len(output) % 4))
    return bytes(output)

def run(work, script, disks, label, timeout=120, extra_files=None):
    work = work.resolve(); tools = work / 'image-tools'
    if os.name == 'nt':
        ctypes.windll.kernel32.SetErrorMode(0x8003)
        ctypes.windll.kernel32.SetPriorityClass(ctypes.windll.kernel32.GetCurrentProcess(), 0x4000)
    items = read_cpio(gzip.decompress((tools / 'initramfs-extra.gz').read_bytes()))
    if extra_files:
        for name, value in extra_files.items():
            if name.startswith('/') or '..' in name.split('/'):
                raise ValueError('Invalid initramfs path')
            items[name] = value
    items['init'] = (stat.S_IFREG | 0o755, script.encode())
    initramfs = tools / (label + '-initramfs.gz')
    initramfs.write_bytes((tools / 'initramfs-virt').read_bytes() + gzip.compress(write_cpio(items), 1, mtime=0))
    qemu = tools / 'qemu/qemu-system-x86_64.exe'
    command = [str(qemu), '-L', str(tools / 'qemu/share'), '-accel', 'tcg,thread=single',
               '-smp', '1', '-m', '512', '-display', 'none', '-serial', 'stdio', '-monitor', 'none',
               '-no-reboot', '-nic', 'none', '-kernel', str(tools / 'kernel'), '-initrd', str(initramfs),
               '-append', 'console=ttyS0 quiet panic=-1']
    for path, writable in disks:
        path = path.resolve()
        if not path.is_file() or not path.is_relative_to(work) or str(path).startswith('\\\\'):
            raise ValueError('Only existing regular image files within the build directory are allowed')
        command += ['-drive', f'file={path.as_posix()},format=raw,if=virtio' + ('' if writable else ',readonly=on')]
    log = tools / (label + '-serial.log')
    (tools / (label + '-command.json')).write_text(json.dumps(command, indent=2))
    with log.open('wb') as output:
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT, timeout=timeout,
                                creationflags=0x08000000 if os.name == 'nt' else 0)
    if result.returncode:
        raise RuntimeError(f'Guest exited {result.returncode}: {log}')
    return log.read_text(errors='replace')

PRELUDE = '''#!/bin/busybox sh
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
modprobe virtio_pci
modprobe virtio_blk
modprobe crc32c_generic
sleep 1
'''
