# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run on the isolated wired sensor machine when ready. This can trigger RF on the automatic build."""
import argparse
import ipaddress
import socket


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', type=ipaddress.IPv4Address, default='192.168.77.1')
    parser.add_argument('--port', type=int, default=5000)
    args = parser.parse_args()
    subnet = ipaddress.IPv4Network((args.board, 24), strict=False)
    if not subnet.is_private or args.board in (subnet.network_address, subnet.broadcast_address):
        parser.error('Use the address of the board on its private sensor /24')
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sensor:
        sensor.connect((str(args.board), args.port))
        source = ipaddress.IPv4Address(sensor.getsockname()[0])
        if source not in subnet or source == args.board:
            raise RuntimeError('Use the isolated Ethernet port on the board’s /24')
        for turn, size in enumerate((12, 16, 17, 24, 32, 36, 50, 52)):
            data = bytes((turn * 37 + j * 91) & 255 for j in range(size))
            sensor.settimeout(150 if not turn else 10)
            sensor.send(data)
            reply = sensor.recv(129)
            if reply != b'OK:' + data[::-1]:
                raise RuntimeError(f'Unexpected response at turn {turn}')
            print(f'{turn+1}/8 verified, {size} bytes sent, {len(reply)} received', flush=True)


if __name__ == '__main__':
    run()
