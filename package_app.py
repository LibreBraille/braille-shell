"""Build Braille Shell's Entware payload and native integration scripts."""
from pathlib import Path, PurePosixPath
import argparse
import gzip
import io
import tarfile

BASE = Path(__file__).resolve().parent
VERSION = '0.2-4'
EXEC = '/opt/bin/bread-app-run /opt/lib/braille-shell/braille-shell --daemon'
BREAD_MENU = '/opt/lib/bread-menuext/bread-menu'
APPS = '/opt/etc/bread-menu/apps.d'


def registry(activity, app_id, name, command, service, menu=True):
    """A bread-menu registration: bread-menu generates the launcher, policy and menu row.

    Without a menu entry (an app another app opens) it generates only the D-Bus policy.
    The program compiles in its activity number, so the registration names it."""
    lines = [f'id={activity}', f'app_id={app_id}', f'name={name}', f'exec={command}',
             *([f'menu={name}'] if menu else []), f'service={service}']
    return ''.join(line + '\n' for line in lines).encode()


def sync_menu(label, service, action, entry='menu entry'):
    """Run bread-menu for SERVICE; 3 means the read-only root defers it to boot."""
    return f'''status=0
/bin/sh {BREAD_MENU} sync --require {service} || status=$?
case "$status" in
    0) ;;
    3) echo '{label}: the root filesystem is read-only; the {entry} is {action} at the next boot.' >&2 ;;
    *) echo "{label}: menu registration failed (bread-menu exit $status)." >&2; exit 1 ;;
esac
'''.encode()


def remove_registry(label, service, filename, entry='menu entry'):
    """Prerm step: withdraw the registration and sync; restore it on failure."""
    return f'''conf={APPS}/{filename}
if [ -e "$conf" ] || [ -L "$conf" ]; then mv -f "$conf" "$conf.removing"; fi
status=0
/bin/sh {BREAD_MENU} sync --require {service} || status=$?
case "$status" in
    0|3)
        rm -f "$conf.removing"
        [ "$status" = 0 ] || echo '{label}: the root filesystem is read-only; the {entry} is removed at the next boot.' >&2 ;;
    *)
        if [ -e "$conf.removing" ] || [ -L "$conf.removing" ]; then mv -f "$conf.removing" "$conf"; fi
        echo "{label}: menu removal failed (bread-menu exit $status)." >&2
        exit 1 ;;
esac
'''.encode()


GUARD = b'''#!/bin/sh
set -eu
[ -z "${IPKG_INSTROOT:-${OPKG_INSTROOT:-}}" ] || exit 0
'''


def archive(files):
    """Deterministic gzip tar; no source tree permissions or timestamps leak in."""
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode='w', format=tarfile.GNU_FORMAT) as tar:
        directories = {parent for name in files for parent in PurePosixPath(name).parents
                       if str(parent) != '.'}
        for directory in sorted(directories):
            info = tarfile.TarInfo('./' + str(directory) + '/')
            info.type, info.mode, info.mtime = tarfile.DIRTYPE, 0o755, 0
            info.uid = info.gid = 0
            info.uname = info.gname = ''
            tar.addfile(info)
        for name, (data, mode) in sorted(files.items()):
            info = tarfile.TarInfo('./' + str(PurePosixPath(name)))
            info.size, info.mode, info.mtime = len(data), mode, 0
            info.uid = info.gid = 0
            info.uname = info.gname = ''
            tar.addfile(info, io.BytesIO(data))
    return gzip.compress(output.getvalue(), compresslevel=9, mtime=0)


# Development Tools starts Braille Shell and focuses it; it has no menu entry.
CONF = registry(1004, 'org.librebraille.BrailleShell', 'braille shell', EXEC, 'braille_shell', menu=False)
INIT = b'''#!/bin/sh
# Entware boot hook. Offline package roots never execute this hook.
set -eu
# Package scripts may run with a PATH that lacks start-stop-daemon.
PATH=/opt/bin:/opt/sbin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH
case "${1:-start}" in
    start) /opt/bin/bread-app-run /opt/lib/braille-shell/braille-shell --daemon ;;
    stop)
        # Wait for the app to exit so package removal never deletes its files under it.
        start-stop-daemon -K -q -x /opt/lib/braille-shell/braille-shell || :
        for second in 1 2 3 4 5; do
            start-stop-daemon -K -t -q -x /opt/lib/braille-shell/braille-shell || break
            sleep 1
        done ;;
    restart) "$0" stop; "$0" start ;;
    *) echo 'Usage: S80braille-shell {start|stop|restart}' >&2; exit 2 ;;
esac
'''
PREINST = GUARD
POSTINST = GUARD + sync_menu('Braille Shell', 'braille_shell', 'added', 'registration') + b'''/opt/lib/braille-shell/update-development-tools.sh || echo 'Braille Shell: Development Tools unchanged.' >&2
/opt/etc/init.d/S80braille-shell start
'''
PRERM = GUARD + b'''case "${1:-}" in upgrade) exit 0 ;; esac
/opt/etc/init.d/S80braille-shell stop
''' + remove_registry('Braille Shell', 'braille_shell', 'braille-shell.conf', 'registration')


def script(name):
    return (BASE / 'source' / name).read_bytes().replace(b'\r\n', b'\n')


def build_ipk(binary, development_tools, output):
    binary, development_tools, output = Path(binary), Path(development_tools), Path(output)
    files = {
        'opt/lib/braille-shell/braille-shell': (binary.read_bytes(), 0o755),
        'opt/lib/braille-shell/development-tools': (development_tools.read_bytes(), 0o755),
        'opt/lib/braille-shell/update-development-tools.sh': (script('update-development-tools.sh'), 0o755),
        'opt/etc/bread-menu/apps.d/braille-shell.conf': (CONF, 0o644),
        'opt/etc/init.d/S80braille-shell': (INIT, 0o755),
    }
    control = f'''Package: braille-shell
Version: {VERSION}
Architecture: armv7-3.2
Section: utils
Reboot-Required: yes
Priority: optional
Maintainer: Braille unlocker contributors
Depends: bread-app-runtime (>= 0.3-1), bread-menuext (>= 0.3-1)
Description: Terminal on the braille display for commercial Braille Reader 2.6 and NLS eReader 3.0.1/3.1.0.
Installed-Size: {sum(len(data) for data, _ in files.values())}
'''.encode()
    scripts = {'control': (control, 0o644), 'preinst': (PREINST, 0o755),
               'postinst': (POSTINST, 0o755), 'prerm': (PRERM, 0o755)}
    payload = archive({'debian-binary': (b'2.0\n', 0o644),
                       'control.tar.gz': (archive(scripts), 0o644),
                       'data.tar.gz': (archive(files), 0o644)})
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(payload)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--development-tools', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=BASE / f'dist/braille-shell_{VERSION}_armv7-3.2.ipk')
    args = parser.parse_args()
    print(build_ipk(args.binary, args.development_tools, args.output))
