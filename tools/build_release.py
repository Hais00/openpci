#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Package the matching development OpenPCI app and DEXT for GitHub Releases."""

import argparse
import plistlib
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tag')
    parser.add_argument('--build-root', required=True, type=Path)
    parser.add_argument('--trusted-client-team',
                        help='Apple team ID of the development-signed clients (Ready) allowed to open the driver')
    args = parser.parse_args()
    version = re.fullmatch(r'v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.([1-9][0-9]*)', args.tag)
    if version is None:
        parser.error('Use vMAJOR.MINOR.BUILD')
    commit = subprocess.check_output(['git', 'rev-parse', '--verify', f'{args.tag}^{{commit}}'],
                                     cwd=ROOT, text=True).strip()
    head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    if commit != head or subprocess.check_output(
        ['git', 'status', '--porcelain', '--untracked-files=no'], cwd=ROOT, text=True
    ).strip():
        parser.error('Build the release from a clean checkout of its tag')
    workspace = args.build_root.resolve()
    workspace.mkdir(parents=True, exist_ok=True)
    artifact = workspace / f'OpenPCI-{args.tag}.zip'
    if artifact.exists():
        parser.error('Select a new build root for this release')
    subprocess.run([sys.executable, str(ROOT / 'tools/build_driver.py'),
                    '--development-build', '--allow-any-userclient-variant', '--release-tag', args.tag,
                    '--build-root', str(workspace),
                    *(['--trusted-client-team', args.trusted_client_team] if args.trusted_client_team else []),
                    '--receipt', str(workspace / 'build-receipt.json')], cwd=ROOT, check=True)
    app, = (workspace / 'DerivedData/Build/Products').glob('*/OpenPCI.app')
    dext = app / 'Contents/Library/SystemExtensions/org.openpci.driver.dext'
    major, minor, build = version.groups()
    for bundle, identity in ((app, 'org.openpci.app'), (dext, 'org.openpci.driver')):
        info_path = bundle / 'Contents/Info.plist'
        if not info_path.is_file():
            info_path = bundle / 'Info.plist'
        with info_path.open('rb') as stream:
            info = plistlib.load(stream)
        if (info['CFBundleIdentifier'], info['CFBundleShortVersionString'], info['CFBundleVersion']) != (
                identity, f'{major}.{minor}', build):
            raise RuntimeError(f'{bundle.name} does not match the release tag')
        subprocess.run(['/usr/bin/codesign', '--verify', '--strict', str(bundle)], check=True)
    subprocess.run(['/usr/bin/ditto', '-c', '-k', '--norsrc', '--keepParent', str(app), str(artifact)],
                   check=True)
    print(artifact)


if __name__ == '__main__':
    main()
