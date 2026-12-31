"""partitions_dump_json.py DUMP: a dump in sfdisk's script format (fdisk's
command O) as the JSON sfdisk -J gives, as far as partitions_compare.py
reads it."""
import json
import re
import sys

table = {"partitions": []}
for line in open(sys.argv[1]):
    head = re.match(r"(label|sector-size): (\S+)$", line)
    if head:
        table["sectorsize" if head[1] == "sector-size" else "label"] = int(head[2]) if head[1] == "sector-size" else head[2]
        continue
    entry = re.match(r"(\S+) : (.*)$", line)
    if not entry:
        continue
    fields = dict(re.findall(r'(\w+)= *("[^"]*"|[^, ]+)', entry[2]))
    partition = {"node": entry[1], "start": int(fields["start"]), "size": int(fields["size"]), "type": fields["type"],
                 "bootable": "bootable" in entry[2].split(", ")}
    if "uuid" in fields:
        partition["uuid"] = fields["uuid"]
        partition["name"] = fields.get("name", '""').strip('"')
    table["partitions"].append(partition)
print(json.dumps({"partitiontable": table}))
