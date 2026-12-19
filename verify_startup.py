"""Run the UI startup on x86 Linux and ARM926 user emulation, without hardware."""
from pathlib import Path
import argparse, stat, gzip, json
from image_guest import run, PRELUDE, read_cpio

def verify(work, image):
    from build import VERSION
    script = PRELUDE + f'RUMO_RELEASE={VERSION}\n' + '''set -e
trap 'echo RUMO_STARTUP_EXIT:$?; poweroff -f' EXIT
modprobe btrfs; modprobe nls_cp437; modprobe nls_ascii; modprobe vfat
mkdir -p /m /boot /state-x86 /state-arm /tmp
insmod /test-evdev.ko || test -d /sys/module/evdev
insmod /test-uinput.ko || test -d /sys/module/uinput
# This guest has a PC keyboard as well as our virtual Q20 keypad. Detach
# only the guest's PS/2 keyboard so production discovery sees the board fixture.
for keyboard in /sys/bus/serio/drivers/atkbd/serio*; do
    test -e "$keyboard" || continue
    echo "${keyboard##*/}" > /sys/bus/serio/drivers/atkbd/unbind
done
mount -t btrfs -o ro,rescue=nologreplay /dev/vda4 /m
mount -t vfat -o ro,iocharset=ascii /dev/vda1 /boot
test -f /boot/rumo-startup.bmp
grep -F "Rumo Micro $RUMO_RELEASE / Powkiddy Q20 Mini" /boot/Rumo-README.txt
/qemu-arm --version
/platform-test-x86 /m/RumoMicro /m/roms /state-x86
/qemu-arm -cpu arm926 /platform-test-arm /m/RumoMicro /m/roms /state-arm
for theme in 0 1 2 3; do
    cmp /state-x86/render-$theme.bmp /state-arm/render-$theme.bmp
done
echo RUMO_ARM_RENDER_MATCHES_X86
/qemu-arm -cpu arm926 /m/RumoMicro/engines/rumo-puzzles --test
echo RUMO_STARTUP_DONE
'''
    extra = {n:(stat.S_IFREG|0o755,(work/n).read_bytes()) for n in ('qemu-arm','platform-test-arm','platform-test-x86')}
    modules = read_cpio(gzip.decompress((work/'image-tools/initramfs-extra.gz').read_bytes()))
    for name in ('evdev', 'uinput'):
        module = next(body for path, (_, body) in modules.items() if path.endswith('/'+name+'.ko'))
        extra['test-'+name+'.ko'] = (stat.S_IFREG|0o644, module)
    log = run(work, script, [(image, False)], 'ui-startup', 240, extra)
    print(log)
    assert 'RUMO_STARTUP_DONE' in log and 'RUMO_STARTUP_EXIT:0' in log
    assert 'RUMO_ARM_RENDER_MATCHES_X86' in log
    assert 'PASS: puzzles render, key input, save and reload' in log
    assert log.count('PASS: 57 native entries') == 2
    assert log.count('PASS: Q20 left function code 100') == 2
    assert log.count('PASS: real Linux evdev detects left function with and without a grab') == 1
    report = {'architectures':['x86_64 Linux','ARM926 QEMU user'],
              'key_codes':[15,14,28,56,100], 'sleep_shortcut':'hold Q20 left function 160 ms',
              'real_evdev_integration':'production reader/hold/rearm passed, including exclusive game grab',
              'ui_and_icon_rows':'ARM and x86 render identically; real production UI startup passed',
              'hardware_tested':False,'physical_card_accessed':False,
              'limits':'Physical keypad and backlight are not simulated by evdev/uinput'}
    (work/'startup-verification.json').write_text(json.dumps(report,indent=2)+'\n')
    return report

if __name__ == '__main__':
    p=argparse.ArgumentParser();p.add_argument('--work',type=Path,required=True);p.add_argument('--image',type=Path,required=True)
    a=p.parse_args();verify(a.work.resolve(),a.image.resolve())
