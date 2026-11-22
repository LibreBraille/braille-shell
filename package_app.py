"""Build Braille Shell's Entware payload and native integration scripts."""
from pathlib import Path
import argparse
import importlib.util

BASE = Path(__file__).resolve().parent
# Share Package Manager's deterministic ipk archive format.
_spec = importlib.util.spec_from_file_location('package_manager_app', BASE.parent / 'package-manager/package_app.py')
_manager = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_manager)
archive = _manager.archive

VERSION = '0.1-2'
POLICY = b'''<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <policy user="root">
    <allow own="com.humanware.app.braille_shell"/>
    <allow send_destination="com.humanware.app.braille_shell"/>
    <allow receive_sender="com.humanware.app.braille_shell"/>
  </policy>
</busconfig>
'''
INIT = b'''#!/bin/sh
# Entware boot hook. Offline package roots never execute this hook.
set -eu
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
PREINST = b'''#!/bin/sh
set -eu
[ -z "${IPKG_INSTROOT:-${OPKG_INSTROOT:-}}" ] || exit 0
if [ -x /opt/lib/braille-shell/integrate.sh ]; then
    /opt/lib/braille-shell/integrate.sh remove
fi
'''
POSTINST = b'''#!/bin/sh
set -eu
[ -z "${IPKG_INSTROOT:-${OPKG_INSTROOT:-}}" ] || exit 0
/opt/lib/braille-shell/integrate.sh install
/opt/lib/braille-shell/update-development-tools.sh || echo 'Braille Shell: Development Tools unchanged.' >&2
/opt/etc/init.d/S80braille-shell start
'''
PRERM = b'''#!/bin/sh
set -eu
[ -z "${IPKG_INSTROOT:-${OPKG_INSTROOT:-}}" ] || exit 0
case "${1:-}" in upgrade) exit 0 ;; esac
/opt/etc/init.d/S80braille-shell stop
/opt/lib/braille-shell/integrate.sh remove
'''


def script(name):
    return (BASE / 'source' / name).read_bytes().replace(b'\r\n', b'\n')


def build_ipk(binary, development_tools, output):
    binary, development_tools, output = Path(binary), Path(development_tools), Path(output)
    files = {
        'opt/lib/braille-shell/braille-shell': (binary.read_bytes(), 0o755),
        'opt/lib/braille-shell/development-tools': (development_tools.read_bytes(), 0o755),
        'opt/lib/braille-shell/integrate.sh': (script('integrate.sh'), 0o755),
        'opt/lib/braille-shell/update-development-tools.sh': (script('update-development-tools.sh'), 0o755),
        'opt/lib/braille-shell/braille-shell.conf': (POLICY, 0o644),
        'opt/etc/init.d/S80braille-shell': (INIT, 0o755),
    }
    control = f'''Package: braille-shell
Version: {VERSION}
Architecture: armv7-3.2
Section: utils
Reboot-Required: yes
Priority: optional
Maintainer: Braille unlocker contributors
Depends: bread-app-runtime (>= 0.3-1), bread-menuext (>= 0.1-3)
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
