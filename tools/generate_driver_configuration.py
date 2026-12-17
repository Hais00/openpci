#!/usr/bin/env python3
"""Render the default OpenPCI DEXT personalities and signing entitlements."""

import argparse
from pathlib import Path
import plistlib


DRIVER = Path(__file__).resolve().parents[1] / 'driver'
BUNDLE = '$(PRODUCT_BUNDLE_IDENTIFIER)'
PCI_SERVICE = 'VFIOUserPCIDriver'
DISPLAY_CLIENT = 'VFIOUserPCIDriverUserClient'
DISPLAY_CLASS = '0x03000000&0xff000000'
AUDIO_CLASS = '0x04030000&0xffffff00'
UPSTREAM_BRIDGE_CLASS = '0x06040000&0xffff0000'


def service(provider, user_class):
    return {
        'CFBundleIdentifier': BUNDLE,
        'IOClass': 'IOUserService',
        'IOProviderClass': provider,
        'IOUserClass': user_class,
        'IOUserServerName': BUNDLE,
        'IOUserServerOneProcess': True,
    }


def user_client(user_class):
    return {'IOClass': 'IOUserUserClient', 'IOUserClass': user_class}


def configuration(link_monitor=False):
    personalities = {}
    transport = []

    def add_pci(name, primary, pci_class, properties):
        match = {'IOPCIClassMatch': pci_class}
        if primary is not None:
            match['IOPCIPrimaryMatch'] = primary
        transport.append(match)
        personalities[name] = {
            **service('IOPCIDevice', PCI_SERVICE),
            **match,
            'IOPCITunnelCompatible': True,
            'IOPropertyMatch': {'IOPCITunnelled': True},
            **properties,
        }

    add_pci('OpenPCIExternalDisplay', None, DISPLAY_CLASS, {
        'OpenPCIUserClientProperties': user_client(DISPLAY_CLIENT),
        'OpenPCIRenderClientProperties': user_client('OpenPCIRenderClient'),
    })
    # The HDA function of any tunneled GPU. The driver accepts only function 1,
    # and a group release still requires the exact display sibling.
    add_pci('OpenPCIResetCompanion', None, AUDIO_CLASS, {
        'OpenPCIResetCompanion': True,
    })
    # Tunneled bridges in a category of their own. The driver acts only on a
    # PCIe switch nested below a Thunderbolt downstream port, such as a GPU's
    # integrated switch, and never takes the bridge from the kernel.
    add_pci('OpenPCIUpstreamLink', None, UPSTREAM_BRIDGE_CLASS, {
        'IOMatchCategory': f'{BUNDLE}.upstream-link',
        'IOUserClass': 'OpenPCIUpstreamLink',
    })
    if link_monitor:
        # Closing a DriverKit PCI session can disable bridge forwarding.
        # Enable this personality only in a hardware diagnostic build.
        add_pci('OpenPCIUpstreamLinkMonitor', None, UPSTREAM_BRIDGE_CLASS, {
            'IOMatchCategory': f'{BUNDLE}.upstream-link-monitor',
            'IOUserClass': 'OpenPCIUpstreamLinkMonitor',
            'OpenPCILinkMonitorClientProperties': user_client('OpenPCIUpstreamLinkMonitorClient'),
        })
    personalities['OpenPCIRecoveryBroker'] = {
        **service('IOUserResources', 'VFIOUserRecoveryBroker'),
        'CFBundleIdentifierKernel': 'com.apple.kpi.iokit',
        'IOResourceMatch': 'IOKit',
        'IOMatchCategory': f'{BUNDLE}.cold-recovery',
        'RecoveryUserClientProperties': user_client('VFIOUserRecoveryUserClient'),
    }

    return {
        'Info.plist': {
            'CFBundleDisplayName': 'OpenPCI',
            'CFBundleName': 'OpenPCI',
            'IOKitPersonalities': personalities,
            'OSBundleUsageDescription': (
                'Allow authorized applications to access external PCIe GPUs through the OpenPCI driver.'
            ),
        },
        'VFIOUserPCIDriver.entitlements': {
            'com.apple.developer.driverkit': True,
            'com.apple.developer.driverkit.transport.pci': transport,
            'com.apple.developer.driverkit.transport.pci.bridge': True,
            'com.apple.security.app-sandbox': True,
        },
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='Check rather than write the generated files')
    parser.add_argument('--link-monitor', action='store_true',
                        help='Enable the tunneled bridge monitor for a local diagnostic build')
    args = parser.parse_args()
    for name, policy in configuration(args.link_monitor).items():
        path = DRIVER / name
        contents = plistlib.dumps(policy)
        if args.check:
            if path.read_bytes() != contents:
                raise SystemExit(f'{path} differs from the generated OpenPCI configuration')
        else:
            path.write_bytes(contents)


if __name__ == '__main__':
    main()
