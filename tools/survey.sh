#!/bin/sh
# sbin/survey on a survey disk (tools/make_survey_disk.sh): what a machine
# QOS hasn't run on has, run once at boot by the module startup as a
# daemon, on terminal 0 (the screen and COM1: an IPMI console or
# Serial-over-LAN shows it) and into the data partition's survey/
# (readable from another system after a reboot). The pauses let COM1 catch
# up: at 115200 baud it sends some 11KB a second, and what it falls more
# than 64KB behind is lost ("[N characters not sent]"); fs and ata log a
# line for every read and write.
sleep 5
echo "=== survey: what this machine has"
echo "=== disks at boot"
/sbin/dmesg ahci AHCI disk
sleep 3
/sbin/dmesg > /data/survey/boot.txt
echo "=== lscpu"
lscpu
lscpu > /data/survey/lscpu.txt
sleep 3
echo "=== lspci"
lspci
lspci -v > /data/survey/lspci.txt
sleep 3
echo "=== ifconfig"
ifconfig
ifconfig > /data/survey/ifconfig.txt
sleep 3
echo "=== partitions"
partitions -v
partitions -v > /data/survey/partitions.txt
sleep 3
echo "=== smartctl"
smartctl
smartctl > /data/survey/smartctl.txt
sleep 3
echo "=== df"
df
df > /data/survey/df.txt
sleep 3
echo "=== lsacpi"
lsacpi
lsacpi > /data/survey/lsacpi.txt
sleep 3
lsacpi DSDT > /data/survey/dsdt.txt
sleep 3
lsmod > /data/survey/lsmod.txt
temperature > /data/survey/temperature.txt
sleep 3
/sbin/dmesg > /data/survey/log.txt
sleep 3
echo "=== survey done"
