# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run on the isolated wired sensor machine when ready. This can trigger RF on the automatic build."""
import argparse
import ipaddress
import socket
import time


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', type=ipaddress.IPv4Address, default='192.168.77.1')
    parser.add_argument('--port', type=int, default=5000)
    parser.add_argument('--check-rearm', action='store_true',
                        help='Exercise three sessions on one boot with UMTS_WIRED_REARM enabled')
    args = parser.parse_args()
    subnet = ipaddress.IPv4Network((args.board, 24), strict=False)
    if not subnet.is_private or args.board in (subnet.network_address, subnet.broadcast_address):
        parser.error('Use the address of the board on its private sensor /24')
    sizes = (12, 16, 17, 24, 32, 36, 50, 52)
    if args.check_rearm:
        sizes += (19, 30, 44)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as first, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as second:
        for sensor in (first, second) if args.check_rearm else (first,):
            sensor.connect((str(args.board), args.port))
            source = ipaddress.IPv4Address(sensor.getsockname()[0])
            if source not in subnet or source == args.board:
                raise RuntimeError('Use the isolated Ethernet port on the board’s /24')
        for turn, size in enumerate(sizes):
            # Request nine is sent immediately by a different client while
            # the first session releases. Then let the one-packet session
            # idle out before sending two more packets from the first client.
            sensor = second if turn == 8 else first
            if turn == 9:
                time.sleep(8)
            data = bytes((turn * 37 + j * 91) & 255 for j in range(size))
            sensor.settimeout(150 if turn in (0, 8, 9) else 10)
            sensor.send(data)
            reply = sensor.recv(129)
            if reply != b'OK:' + data[::-1]:
                raise RuntimeError(f'Unexpected response at turn {turn+1}')
            print(f'{turn+1}/{len(sizes)} verified, {size} bytes sent, {len(reply)} received', flush=True)


if __name__ == '__main__':
    run()
