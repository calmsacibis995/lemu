#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Write run.sh, run.cmd and README.txt of a MINIX kit.

All the PC kits of MINIX come from this one table, so that they stay alike.

usage: mkkit.py GUEST DIR    the files of one kit
       mkkit.py -vm GUEST DIR  run.sh (and runs.sh) and README.md for a VM
                             folder: ~/code/lemu/build-all and a raw disk
       mkkit.py -list        the guests, one line each: key, kit, disks, ROMs
"""
import os
import sys

# XT: an IBM PC XT as in ../xt/qnx12. The system board switches say 640 KB,
# CGA 80x25 and two floppy drives. The fixed disk adapter is IBM's (Xebec)
# with its own BIOS, 62X0822. xt-model.bin: the model byte FE of an XT, because
# MINIX 1.3 reads it to choose the interrupt of the disk. no-wrap-seek: the
# floppy driver of MINIX 1 reads on a wrong track after a retry without it.
# thre-kick=off: COM1 is an INS8250, as in the PC. MINIX 1 hangs without it.
XT = ['-M isapc,fd-bootchk=off -cpu 486 -m 1',
      '-device loader,file=fw/xt-model.bin,addr=0xffffe,force-raw=on',
      '-global isa-pcspk.xt-switches=0x6d',
      '-vga std -global isa-vga.cga-crtc=on',
      '-option-rom fw/ibm-xebec-62x0822-1985.bin',
      '-drive file={disk},if=none,id=hd0,format={fmt}',
      '-device xt-hdc,drive0=hd0',
      '-drive file=boot.img,if=floppy,index=0,id=fd0,format=raw',
      '-drive file=root.img,if=floppy,index=1,id=fd1,format=raw',
      '-global isa-fdc.no-wrap-seek=on -global isa-fdc.fallback=120',
      '-global isa-fdc.fixed-rate=on',
      '-boot order=a,menu=off',
      '-global isa-serial.thre-kick=off -serial null',
      '-nic none']
IDE = ['-drive file={disk},if=none,id=hd0,format={fmt}',
       '-device ide-hd,drive=hd0,bus=ide.0,unit=0',
       '-boot order=c,menu=off']


def pc(card, cpu='486', mem=16, vga='std', extra=()):
    return (['-M pc -cpu %s -m %d' % (cpu, mem), '-rtc base=localtime',
             '-vga %s' % vga] + IDE + list(extra) +
            ['-serial null', '{nic}'], card)


NE = 'ne2k_isa,iobase=0x300,irq=9'
P3 = dict(cpu='pentium3', mem=256)
IC = ['-icount shift=3,sleep=on']

GUESTS = {}


def guest(key, kit, ver, args, card='', **kw):
    GUESTS[key] = dict(key=key, kit=kit, ver=ver, args=args, card=card, **kw)


OLDSTOP = ('To stop, type sync, wait for the prompt, then quit QEMU. This '
           'MINIX has no shutdown command.')
HALT = ('To stop, type {cmd} as root, wait until the machine is halted, then '
        'quit QEMU. If you quit before that, the next start checks the disk.')
XTBOOT = ('{name} starts from the boot floppy (boot.img). At the menu press = '
          'to start. Then type the date as MMDDYYhhmmss, for example '
          '{date}.\nLog in as root. There is no password.')

for key, v, date, book in (
        ('11', '1.1', '010187120000', '1987'),
        ('12', '1.2', '010188120000', '1987'),
        ('13', '1.3', '010189120000', '1988')):
    guest(key, 'minix%sxt-lemu' % key, v, XT, xt=True, cpu='8088',
          roms='bios.bin vgabios-stdvga.bin',
          where='an IBM PC XT: 640 KB, CGA, two floppy drives and a 10 MB '
                'disk')

GUESTS['11'].update(
    head='MINIX 1.1 (Andrew S. Tanenbaum, 1987), the MINIX of the first '
         'edition of the book',
    login=XTBOOT.format(name='MINIX', date='010187120000'),
    use=['C: cc -o hello hello.c, then hello. The editor is mined.',
         '/usr is the hard disk (/dev/hd1): all the floppies of 1.1, with the '
         'source of MINIX in /usr/src and /usr/commands, and the tests in '
         '/usr/test. /usr/doc/READ_ME has the changes since the book.'],
    notes=['The five floppies come from the archive of the Unix Heritage '
           'Society. MINIX 1.1 has no installer for a hard disk. This kit has '
           'a disk made on another computer, with all the files.',
           'boot.img is the original boot floppy with three changed bytes: '
           'the root floppy is in drive B (two bytes), and a stray LOCK '
           'prefix, which a 286 and up refuse, is a NOP.',
           '/etc/rc mounts the hard disk and not the floppy.'])
GUESTS['12'].update(
    head='MINIX 1.2 (Andrew S. Tanenbaum, 1987)',
    login=XTBOOT.format(name='MINIX', date='010188120000'),
    use=['C: cc -o hello hello.c, then ./hello. The editor is mined.',
         '/usr is the hard disk (/dev/hd1): all the files of 1.2, with the '
         'source of MINIX in /usr/src and /usr/commands.'],
    notes=['Warren Toomey made these floppies again in the 1990s from his '
           '1.2 system and the patches on Usenet.',
           'boot.img is his boot floppy with two changes: the root floppy is '
           'in drive B, and the disk driver uses 17 sectors a track, as IBM '
           'disks have. His was compiled for an RLL disk with 25.'])
GUESTS['13'].update(
    head='MINIX 1.3 (Andrew S. Tanenbaum, 1988)',
    login=XTBOOT.format(name='MINIX', date='010189120000'),
    use=['C: cc -F -o hello hello.c, then hello. cc needs -F because 640 KB '
         'is not enough to run its parts at the same time. The editor is '
         'mined. /usr/local/bin has vi, less, kermit and patch.',
         '/usr is the hard disk (/dev/hd1): all the files of 1.3d, with the '
         'source of MINIX in /usr/src and /usr/commands.'],
    notes=['The floppies are a 1.3d that Warren Toomey made again from his '
           'system.',
           'boot.img is his boot floppy with two changes: the root floppy is '
           'in drive B, and the disk driver uses 17 sectors a track, as IBM '
           'disks have. His was compiled for an RLL disk with 25.'])

# MINIX 1.7 and 2.0 on a 486 with an NE2000
OLD = ('The boot monitor waits for = or Enter; it goes on by itself after a '
       'few seconds.\nLog in as root. {pw}')
NOPW = 'There is no password.'
PW = 'The password is minix.'
OLDUSE = ['C: cc -o hello hello.c, then ./hello. Editors: elvis (vi), elle '
          '(Emacs), mined. Manual: man NAME.',
          'The source of MINIX is in /usr/src. To make a new kernel: '
          'cd /usr/src/tools, then make hdboot.']


def old(key, ver, year, head, net, telnet, card=NE, notes=(), use=()):
    args, card = pc(card)
    guest(key, 'minix%sx86-lemu' % key, ver, args, card, cpu='486',
          roms='bios-256k.bin vgabios-stdvga.bin',
          where='a 486 PC: 16 MB, VGA, a 128 MB IDE disk and %s' %
                ('a WD8003E' if 'wd8003' in card else 'an NE2000'),
          head=head, login=OLD.format(pw=PW if telnet else NOPW), use=OLDUSE + list(use),
          port=24000 + int(key) if telnet else 0, net=net, notes=list(notes),
          stop=HALT.format(cmd='shutdown -h now'))


FIX = ('Network: QEMU user networking, fixed address 10.0.2.15 (see '
       '/etc/rc.net).')
DYN = 'Network: QEMU user networking, address by DHCP.'
SRV = ' MINIX has telnet, ftp, rlogin and rsh, as client and as server.'
old('170', '1.7.0', 1995, 'MINIX 1.7.0 (Andrew S. Tanenbaum and Kees J. Bot, '
    '1995)', FIX + ' telnet and rlogin are here, but no telnet server.',
    False, card='wd8003,iobase=0x280,irq=5,membase=0xd0000')
old('171', '1.7.1', 1995, 'MINIX 1.7.1 (1995)', FIX +
    ' telnet and rlogin are here, but no telnet server.', False)
old('172', '1.7.2', 1996, 'MINIX 1.7.2 (1996)', FIX +
    ' telnet, ftp and rlogin work from MINIX to other computers. Its telnet '
    'server refuses a computer without a name in the DNS.', False)
old('174', '1.7.4', 1996, 'MINIX 1.7.4 (1996)', FIX + SRV, True)
old('175', '1.7.5', 1996, 'MINIX 1.7.5 (1996), the last one before 2.0', FIX +
    SRV, True)
old('200', '2.0.0', 1997, 'MINIX 2.0.0 (1996), the MINIX of the second '
    'edition of the book', FIX + SRV, True)
old('202', '2.0.2', 1998, 'MINIX 2.0.2 (1998)', FIX + SRV, True)
old('203', '2.0.3', 2001, 'MINIX 2.0.3 (2001)', DYN + SRV +
    ' urlget gets files from web servers.', True)
old('21', '2.1', 2001, 'MINIX 2.1 (2001), a test version on the way to 2.0.4',
    DYN + SRV + ' urlget gets files from web servers.', True)
old('204', '2.0.4', 2003, 'MINIX 2.0.4 (2003), the last MINIX 2', DYN + SRV +
    ' urlget gets files from web servers.', True)


# MINIX 3
NET3 = DYN + ' MINIX has telnet and ftp servers.'
P31 = ('packman installs more packages from the install CD of this version.')
EDE = ('X11: startx starts the EDE desktop (1152x768). In the file .xinitrc '
       'write xterm & and exec twm for a plain twm. Ctrl-Alt-Backspace ends '
       'X.')
TWM = ('X11: startx gives twm with xterm ({res}). The left button on the '
       'background has the menu. A new window waits for a click. '
       'Ctrl-Alt-Backspace ends X.')
STORE = ('pkgin gets packages from the store at www.minix3.org, which still '
         'works: pkgin update, pkgin avail, pkgin install NAME.')
CC31 = ('C: cc -o hello hello.c, then ./hello. Editors: vi, elle (Emacs), '
        'mined. Manual: man NAME. The source of MINIX is in /usr/src.')
VT = 'Alt-F2, Alt-F3 and Alt-F4 are more consoles.'


def three(key, ver, head, use, net=NET3, notes=(), vga='cirrus',
          nic='ne2k_pci', extra=(), disk='2 GB', telnet=True, mem=256, pw=PW,
          stop='shutdown'):
    args, card = pc(nic, vga=vga, cpu='pentium3', mem=mem, extra=extra)
    guest(key, 'minix%sx86-lemu' % key, ver, args, card, cpu='X86',
          roms='bios-256k.bin vgabios-%s.bin %s' %
               ('stdvga' if vga == 'std' else vga,
                'efi-e1000.rom' if nic == 'e1000' else
                'efi-ne2k_pci.rom' if nic == 'ne2k_pci' else ''),
          where='a PC: Pentium III, %d MB, %s, a %s IDE disk and %s' %
                (mem, {'std': 'VGA', 'cirrus': 'a Cirrus GD5446'}[vga], disk,
                 'an Intel E1000' if nic == 'e1000' else 'an NE2000'),
          head=head, use=list(use) + [VT], port=24000 + int(key) if telnet
          else 0, net=net, notes=list(notes),
          login='MINIX starts by itself after a few seconds.\n'
                'Log in as root. ' + pw,
          stop=HALT.format(cmd=stop))


# 3.1.0 and 3.1.1 time their IDE and NE2000 drivers with loops that are too
# short for a fast host, so they run at 125 MIPS.
three('310', '3.1.0', 'MINIX 3.1.0 (2005), the first MINIX 3, on the CD of '
      'the third edition of the book',
      [CC31, 'Also here: emacs, lynx, kermit, python and bzip2.'],
      vga='std', nic=NE, extra=IC, disk='1 GB')
three('311', '3.1.1', 'MINIX 3.1.1 (2006)', [CC31], vga='std', nic=NE,
      extra=IC, disk='1 GB')
three('312', '3.1.2', 'MINIX 3.1.2a (2006)',
      [CC31, 'All the packages of the CD are installed: gcc is in '
       '/usr/gnu/bin. Also emacs, vim, perl, python, lynx and bash.',
       TWM.format(res='1280x1024')], disk='1 GB')
three('313', '3.1.3', 'MINIX 3.1.3a (2007)',
      [CC31, 'Most packages of the CD are installed: emacs, vim, perl, '
       'python, lynx, links and bash.', EDE], disk='1 GB')
three('315', '3.1.5', 'MINIX 3.1.5 (2009)',
      [CC31, 'The packages of the CD are installed: emacs, vim, perl, '
       'python, lynx, links and bash.', EDE, P31], disk='1.5 GB')
three('316', '3.1.6', 'MINIX 3.1.6 (2010)',
      [CC31, 'The packages of the CD are installed: emacs, vim, perl, '
       'python, lynx, links and bash.', EDE, P31])
three('317', '3.1.7', 'MINIX 3.1.7 (2010)',
      [CC31, 'The packages of the CD are installed: emacs, vim, perl, '
       'python, lynx, links and bash.', EDE, P31])
three('318', '3.1.8', 'MINIX 3.1.8 (2010)',
      [CC31, 'Also here: bash, vim, nano, links, figlet and GNU make.',
       TWM.format(res='1280x1024'), STORE])
three('320', '3.2.0', 'MINIX 3.2.0 (2012), the first one with clang and much '
      'of the NetBSD programs',
      ['C: clang -o hello hello.c, then ./hello. Editors: vi, vim, nano, '
       'mined. Manual: man NAME. The source of MINIX is in /usr/src.',
       'Also here: bash, links, nethack, cowsay, figlet and GNU make.',
       TWM.format(res='1152x768'), STORE],
      extra=['-no-reboot'],
      notes=['-no-reboot: shutdown of MINIX 3.2.0 starts the PC again. With '
             'it, QEMU ends then.'])
three('321', '3.2.1', 'MINIX 3.2.1 (2013)',
      ['C: cc -o hello hello.c, then ./hello (cc is clang). Editors: vi, '
       'vim, mined. Manual: man NAME. The source of MINIX is in /usr/src.',
       'Also here: bash, links, nethack, cowsay, figlet and GNU make.',
       TWM.format(res='1152x768'), STORE])
three('330', '3.3.0', 'MINIX 3.3.0 (2014)',
      ['C: clang -o hello hello.c, then ./hello. Editors: vi, vim, nano, '
       'mined. Manual: man NAME.',
       'Also here: bash, mc, lynx, links, perl, cowsay, figlet and GNU make. '
       'There is no X11 for 3.3.0.', STORE], vga='std', disk='4 GB',
      stop='shutdown -p now', net=NET3)


def lines(g, disk, fmt, nic, cont):
    a = [x.format(disk=disk, fmt=fmt, nic=nic) for x in g['args']]
    return ''.join(' %s %s\n' % (x, cont) for x in a)


def title(g):
    return 'MINIX %s %s' % (g['ver'], 'IBM PC XT' if g.get('xt') else
                            g['cpu'] + ' PC' if g['cpu'] != 'X86' else
                            'X86 PC')


def nic(g, user=True, mac=None):
    if not g['card']:
        return ''
    net = 'user' if user else '"${LEMU_NIC:-vmnet-bridged,ifname=en0}"'
    if user and g.get('port'):
        net += ',hostfwd=tcp:127.0.0.1:%d-:23' % g['port']
    s = '-netdev %s,id=net0 -device %s,netdev=net0' % (net, g['card'])
    if mac:
        s += ',mac=' + mac
    return s


def kit(g, d):
    disk = 'minix%s.qcow2' % g['key']
    note = ('# The PC of %s: see README.txt.\n' % title(g))
    with open(os.path.join(d, 'run.sh'), 'w') as f:
        f.write('''#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-i386 ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-i386 ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-i386 ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-i386 ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
%sexec "$q" \\
 -name "%s" \\
%s -monitor stdio \\
 "$@"
''' % (note, title(g), lines(g, disk, 'qcow2', nic(g), '\\')))
    os.chmod(os.path.join(d, 'run.sh'), 0o755)
    with open(os.path.join(d, 'run.cmd'), 'w') as f:
        f.write('''@echo off
cd /d "%%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%%PROCESSOR_ARCHITECTURE%%"=="ARM64" set arch=arm64
if /i "%%PROCESSOR_ARCHITEW6432%%"=="ARM64" set arch=arm64
rem %s: see run.sh and README.txt.
bin\\windows-%%arch%%\\qemu-system-i386.exe ^
 -name "%s" ^
%s -monitor stdio ^
 %%*
''' % (title(g), title(g), lines(g, disk, 'qcow2', nic(g), '^')))
    p = ['%s, on %s' % (g['head'], g['where']), '',
         'Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 '
         'with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or '
         'arm64).', g['login']] + g['use']
    if g.get('net'):
        p.append(g['net'])
    if g.get('port'):
        p.append('telnet localhost %d logs in over the network. The port '
                 'listens on this computer only.' % g['port'])
    p += [g.get('stop', OLDSTOP),
          'macOS: if the binary is blocked, run xattr -cr . in this folder.']
    if g['notes']:
        p += ['', 'Notes'] + ['- ' + n for n in g['notes']]
    p += ['', 'MINIX is free software since 2000 (BSD licence).',
          'AI agents (macOS, Linux): in this folder, claude mcp add lemu -s '
          'user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an '
          'Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or '
          'bin/linux-aarch64) lets an agent such as Claude Code see the '
          'screen and use the keyboard and mouse of the running VM. See '
          'MCP.md in the QEMU source.',
          'QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, '
          'see bin/COPYING). qemu-system-i386 --version names the commit.']
    with open(os.path.join(d, 'README.txt'), 'w') as f:
        f.write('\n'.join(p) + '\n')


def vm(g, d):
    def put(name, nicarg, what):
        with open(os.path.join(d, name), 'w') as f:
            f.write('#!/bin/sh\n# %s on LEMU, %s\ncd "$(dirname "$0")" || '
                    'exit 1\nexec "${QEMU:-$HOME/code/lemu/build-all/'
                    'qemu-system-i386}" \\\n -name "%s" \\\n%s -monitor stdio '
                    '\\\n "$@"\n' % (title(g), what, title(g), lines(
                        g, 'minix%s.img' % g['key'], 'raw', nicarg,
                        '\\').replace('fw/', '')))
        os.chmod(os.path.join(d, name), 0o755)
    if g.get('net', '').startswith(DYN):
        put('run.sh', nic(g, False, '52:54:00:4d:58:%02x' %
                          (int(g['key'].ljust(3, '0')) % 251)),
            "on the user's LAN (bridged)")
        put('runs.sh', nic(g), 'with QEMU NAT')
    else:
        put('run.sh', nic(g), 'with QEMU NAT' if g['card'] else 'no network')
    lan = g.get('net', '').startswith(DYN)
    p = ['# ' + title(g), '', g['head'] + ', on ' + g['where'] + '.', '',
         '- `./run.sh` starts it' +
         (' on the LAN (bridged, address by DHCP). `./runs.sh` uses QEMU NAT.'
          if lan else '.')]
    p += ['- ' + x for x in g['login'].split('\n') + g['use']]
    if g.get('net') and not lan:
        p.append('- ' + g['net'])
    if g.get('port'):
        p.append('- `telnet localhost %d` with `./%s`.' %
                 (g['port'], 'runs.sh' if lan else 'run.sh'))
    p += ['- ' + x for x in [g.get('stop', OLDSTOP)] + g['notes']]
    p += ['- Kit: %s.tar.lz, from machines/minix in LEMU (mkkit.py has the '
          'options of all MINIX versions).' % g['kit']]
    with open(os.path.join(d, 'README.md'), 'w') as f:
        f.write('\n'.join(p) + '\n')


if __name__ == '__main__':
    a = sys.argv[1:]
    if a == ['-list']:
        for g in GUESTS.values():
            print(g['key'], g['kit'], 'xt' if g.get('xt') else 'pc',
                  g['roms'], sep='|')
    elif len(a) == 3 and a[0] == '-vm':
        vm(GUESTS[a[1]], a[2])
    elif len(a) == 2 and a[0] in GUESTS:
        kit(GUESTS[a[0]], a[1])
    else:
        sys.exit(__doc__)
