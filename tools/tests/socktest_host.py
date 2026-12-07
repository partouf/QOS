#!/usr/bin/env python3
"""The host side of test/socktest (Src/user/socktest), on QEMU's user
network (tools/tests/socktest.sh runs both):
  UDP echo on 127.0.0.1:7101, TCP echo on 127.0.0.1:7102 (the guest's
  10.0.2.2); 7199 left closed;
  a TCP client to 127.0.0.1:7000 (forwarded to the guest's 7000): sends a
  line, expects it back, closes;
  a UDP sender to 127.0.0.1:7001 (forwarded): sends "udp in" until it
  gets "udp back".
Prints what the client and sender saw; exits with 0 if both succeeded.
Usage: socktest_host.py SECONDS"""
import socket
import sys
import threading
import time

seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 90
deadline = time.time() + seconds
results = {}


def udp_echo():
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind(("127.0.0.1", 7101))
    server.settimeout(1)
    while time.time() < deadline:
        try:
            data, source = server.recvfrom(2048)
        except socket.timeout:
            continue
        server.sendto(data, source)


def tcp_echo_connection(connection):
    with connection:
        while True:
            data = connection.recv(65536)
            if not data:
                return
            connection.sendall(data)


def tcp_echo():
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", 7102))
    server.listen(8)
    server.settimeout(1)
    while time.time() < deadline:
        try:
            connection, _ = server.accept()
        except socket.timeout:
            continue
        threading.Thread(target=tcp_echo_connection, args=(connection,), daemon=True).start()


def tcp_client():
    line = b"hello from the host\n"
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", 7000), timeout=3) as client:
                client.sendall(line)
                got = b""
                while len(got) < len(line):
                    data = client.recv(256)
                    if not data:
                        break
                    got += data
                if got == line:
                    client.shutdown(socket.SHUT_WR)
                    rest = client.recv(256)
                    results["tcp client"] = "ok" if rest == b"" else "extra bytes %r" % rest
                    return
        except OSError:
            pass
        time.sleep(0.5)
    results["tcp client"] = "no echo"


def udp_sender():
    sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sender.settimeout(0.5)
    while time.time() < deadline:
        sender.sendto(b"udp in", ("127.0.0.1", 7001))
        try:
            data, _ = sender.recvfrom(2048)
        except OSError:
            continue
        if data == b"udp back":
            results["udp sender"] = "ok"
            return
    results["udp sender"] = "no answer"


for target in (udp_echo, tcp_echo):
    threading.Thread(target=target, daemon=True).start()
workers = [threading.Thread(target=target) for target in (tcp_client, udp_sender)]
for worker in workers:
    worker.start()
for worker in workers:
    worker.join()
for name in sorted(results):
    print("socktest_host: %s: %s" % (name, results[name]))
sys.exit(0 if all(value == "ok" for value in results.values()) else 1)
