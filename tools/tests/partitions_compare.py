"""partitions_compare.py OURS.json SFDISK.json FLAGS NAME: whether the
partition table reader (partitions_dump) found what sfdisk -J reports, and
exactly the expected flags (partition_table.h). sfdisk lists an MBR's
extended partition as well; the reader leaves containers out. Prints one
line; exit 1 on a difference."""
import json
import sys

ours = json.load(open(sys.argv[1]))
expected_flags = int(sys.argv[3])
name = sys.argv[4]
if sys.argv[2] == "none":
    want = {"label": "none", "partitions": []}
else:
    table = json.load(open(sys.argv[2]))["partitiontable"]
    want = {"label": table["label"], "partitions": []}
    unit = table.get("sectorsize", 512) // 512  # the reader counts in 512 bytes
    for p in table.get("partitions", []):
        number = int(p["node"].rsplit("img", 1)[1])
        if table["label"] == "dos":
            if p["type"] in ("5", "f", "85"):
                continue  # the extended partition: a container
            want["partitions"].append({"number": number, "start": p["start"] * unit, "size": p["size"] * unit, "type": p["type"],
                                       "active": bool(p.get("bootable", False)), "logical": number >= 5})
        else:
            want["partitions"].append({"number": number, "start": p["start"] * unit, "size": p["size"] * unit,
                                       "type": p["type"].upper(), "uuid": p["uuid"].upper(),
                                       "name": p.get("name", "")})

problems = []
if ours["label"] != want["label"]:
    problems.append(f"label {ours['label']}, sfdisk {want['label']}")
if ours["flags"] != expected_flags:
    problems.append(f"flags {ours['flags']}, expected {expected_flags}")
if ours["partitions"] != want["partitions"]:
    problems.append(f"partitions\n    ours:   {ours['partitions']}\n    sfdisk: {want['partitions']}")
if problems:
    print(f"partitions {name}: FAILED: " + "; ".join(problems))
    sys.exit(1)
print(f"partitions {name}: ok ({ours['label']}, {len(ours['partitions'])} partitions, flags {ours['flags']})")
