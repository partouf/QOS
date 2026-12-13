#!/usr/bin/env python3
# The host side of tools/tests/dns.sh: a whole network for QEMU's socket
# backend (-nic socket,udp=127.0.0.1:LISTEN,localaddr=127.0.0.1:QEMU). It
# answers ARP for any address and plays a hostile nameserver on port 53
# (the guest's etc/resolv.conf: nameserver 10.0.2.2): each test name gets
# its own behaviour (below). Every query's ID and source port is logged, to
# show they're random. Ends after SECONDS.
#
#   python3 -I tools/tests/dns_host.py SECONDS LISTEN QEMU
import socket, struct, sys, time, random

SECONDS = float(sys.argv[1])
LISTEN = int(sys.argv[2])   # QEMU sends its frames here
QEMU = int(sys.argv[3])     # QEMU's localaddr port
FORGED = 50                 # forged answers per query of spoofonly.test
MY_MAC = bytes.fromhex("525400123499")

def checksum(data):
    if len(data) % 2:
        data += b"\0"
    s = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return (~s) & 0xFFFF

def ip_packet(src, dst, proto, payload):
    header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(payload), random.randrange(65536), 0, 64, proto, 0, src, dst)
    header = header[:10] + struct.pack("!H", checksum(header)) + header[12:]
    return header + payload

def udp_packet(src, dst, sport, dport, data):
    udp = struct.pack("!HHHH", sport, dport, 8 + len(data), 0) + data
    pseudo = src + dst + struct.pack("!BBH", 0, 17, len(udp))
    c = checksum(pseudo + udp) or 0xFFFF
    udp = udp[:6] + struct.pack("!H", c) + udp[8:]
    return ip_packet(src, dst, 17, udp)

def tcp_rst(src, dst, sport, dport, seq):
    tcp = struct.pack("!HHIIBBHHH", sport, dport, 0, (seq + 1) & 0xFFFFFFFF, 5 << 4, 0x14, 0, 0, 0)
    pseudo = src + dst + struct.pack("!BBH", 0, 6, len(tcp))
    tcp = tcp[:16] + struct.pack("!H", checksum(pseudo + tcp)) + tcp[18:]
    return ip_packet(src, dst, 6, tcp)

def name_of(query):
    labels, i = [], 12
    while query[i]:
        labels.append(query[i + 1:i + 1 + query[i]].decode())
        i += 1 + query[i]
    return ".".join(labels), query[12:i + 5]   # the name and the whole question

def answer(qid, question, records, rcode=0, flags=0x8180, ancount=None):
    head = struct.pack("!HHHHHH", qid, (flags & ~0xF) | rcode, 1, len(records) if ancount is None else ancount, 0, 0)
    return head + question + b"".join(records)

def a_record(address, length=None):
    rdata = socket.inet_aton(address)
    return struct.pack("!HHHIH", 0xC00C, 1, 1, 60, 4 if length is None else length) + rdata

def cname_loop(question):
    # a CNAME whose name is a pointer to itself (the offset of its own rdata)
    return struct.pack("!HHHIHH", 0xC00C, 5, 1, 60, 2, 0xC000 | (12 + len(question) + 12))

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("127.0.0.1", LISTEN))
guest_mac = None
log = sys.stdout

def send_frame(dst_mac, ethertype, payload):
    sock.sendto(dst_mac + MY_MAC + struct.pack("!H", ethertype) + payload, ("127.0.0.1", QEMU))

def reply_udp(src_ip, sport, dst_ip, dport, data):
    send_frame(guest_mac, 0x0800, udp_packet(src_ip, dst_ip, sport, dport, data))

deadline = time.monotonic() + SECONDS
while True:
    left = deadline - time.monotonic()
    if left <= 0:
        break
    sock.settimeout(left)
    try:
        frame, _ = sock.recvfrom(65536)
    except socket.timeout:
        break
    dst, src, ethertype = frame[:6], frame[6:12], struct.unpack("!H", frame[12:14])[0]
    body = frame[14:]
    if ethertype == 0x0806 and struct.unpack("!H", body[6:8])[0] == 1:   # ARP request
        guest_mac = src
        sender_ip, target_ip = body[14:18], body[24:28]
        arp = struct.pack("!HHBBH", 1, 0x0800, 6, 4, 2) + MY_MAC + target_ip + src + sender_ip
        send_frame(src, 0x0806, arp)
        continue
    if ethertype != 0x0800:
        continue
    guest_mac = src
    ihl = (body[0] & 0xF) * 4
    proto, ip_src, ip_dst = body[9], body[12:16], body[16:20]
    seg = body[ihl:]
    if proto == 6:   # TCP: refuse (the TC test's fallback)
        sport, dport, seq = struct.unpack("!HHI", seg[:8])
        flags = seg[13]
        log.write("tcp %s:%d -> port %d flags %#x\n" % (socket.inet_ntoa(ip_src), sport, dport, flags))
        if flags & 0x02:
            send_frame(src, 0x0800, tcp_rst(ip_dst, ip_src, dport, sport, seq))
        continue
    if proto != 17:
        continue
    sport, dport = struct.unpack("!HH", seg[:4])
    query = seg[8:]
    if dport != 53 or len(query) < 17:
        continue
    qid = struct.unpack("!H", query[:2])[0]
    name, question = name_of(query)
    log.write("query id %#06x from port %d: %s\n" % (qid, sport, name))
    ok = lambda data, src_ip=ip_dst, from_port=53: reply_udp(src_ip, from_port, ip_src, sport, data)
    if name == "ok.test":
        ok(answer(qid, question, [a_record("192.0.2.1")]))
    elif name == "id.test":       # forged: wrong ID first, then the real one
        ok(answer(qid ^ 0x5A5A, question, [a_record("6.6.6.6")]))
        time.sleep(0.1)
        ok(answer(qid, question, [a_record("192.0.2.2")]))
    elif name == "port.test":     # forged: right ID, from another port
        ok(answer(qid, question, [a_record("6.6.6.6")]), from_port=5353)
        time.sleep(0.1)
        ok(answer(qid, question, [a_record("192.0.2.3")]))
    elif name == "addr.test":     # forged: right ID, from another address
        ok(answer(qid, question, [a_record("6.6.6.6")]), src_ip=socket.inet_aton("10.0.2.9"))
        time.sleep(0.1)
        ok(answer(qid, question, [a_record("192.0.2.4")]))
    elif name == "spoofonly.test":  # only forged answers (every wrong ID but one)
        for _ in range(FORGED):
            ok(answer((qid + random.randrange(1, 65536)) & 0xFFFF, question, [a_record("6.6.6.6")]))
    elif name == "loop.test":     # a CNAME pointing at itself, then an address
        ok(answer(qid, question, [cname_loop(question), a_record("192.0.2.5")]))
    elif name == "short.test":    # cut off in the middle of its answer
        ok(answer(qid, question, [a_record("192.0.2.6")])[:-3])
    elif name == "biglen.test":   # an rdlength far past the end
        ok(answer(qid, question, [a_record("192.0.2.7", length=0xFFFF)]))
    elif name == "badlen.test":   # an A record of 5 bytes
        ok(answer(qid, question, [a_record("192.0.2.8", length=5) + b"\0"]))
    elif name == "count.test":    # claims 60000 answers, carries one
        ok(answer(qid, question, [a_record("192.0.2.9")], ancount=60000))
    elif name == "many.test":     # 60 addresses (more than musl's 48)
        ok(answer(qid, question, [a_record("198.51.100.%d" % i) for i in range(1, 61)]))
    elif name == "garbage.test":  # the right ID, then random bytes
        ok(struct.pack("!H", qid) + bytes(random.randrange(256) for _ in range(300)))
    elif name == "tc.test":       # truncated: musl falls back to TCP (refused here)
        ok(answer(qid, question, [], flags=0x8380))
    elif name == "servfail.test":
        ok(answer(qid, question, [], rcode=2))
    elif name == "nx.test":
        ok(answer(qid, question, [], rcode=3))
    elif name == "silent.test":
        pass
