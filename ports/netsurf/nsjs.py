#!/usr/bin/env python3
"""The host side of NetSurf's remote JavaScript console (the option
js_console, desktop/qos_js_console.h): runs JavaScript in the page NetSurf
on QOS shows and prints the result.

    nsjs.py [-H HOST] [-p PORT] [CODE...]

Each CODE runs in turn; without any, lines typed at the prompt do. HOST
defaults to 127.0.0.1 (QEMU forwards the port, Output/ports/netsurf/drive.sh
with JSCONSOLE=PORT), PORT to 7080."""

import argparse
import socket
import sys


def run(sock, address, code):
    """The reply comes in pieces: each datagram's first byte is '+' if more
    follow, '.' in the last"""
    sock.sendto(code.encode('utf-8'), address)
    reply = b''
    while True:
        try:
            piece, _ = sock.recvfrom(65536)
        except socket.timeout:
            return reply.decode('utf-8', 'replace') + '(no answer within the time limit: is NetSurf running with --js_console?)'
        reply += piece[1:]
        if piece[:1] != b'+':
            return reply.decode('utf-8', 'replace')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('-H', '--host', default='127.0.0.1')
    parser.add_argument('-p', '--port', type=int, default=7080)
    parser.add_argument('-t', '--timeout', type=float, default=10.0)
    parser.add_argument('code', nargs='*')
    arguments = parser.parse_args()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(arguments.timeout)
    address = (arguments.host, arguments.port)
    if arguments.code:
        for code in arguments.code:
            print(run(sock, address, code))
        return
    while True:
        try:
            code = input('js> ')
        except EOFError:
            print()
            return
        if code.strip():
            print(run(sock, address, code))


if __name__ == '__main__':
    sys.exit(main())
