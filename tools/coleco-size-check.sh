#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Fail the ColecoVision FujiNet build if the code+data image reaches $F800.
# The FujiNet ColecoVision cartridge repaints $F800-$FFFF as its mailbox, so
# nothing of ours may live there (and the NMI handler must never read it).
# usage: coleco-size-check.sh <binary> <max-bytes>
bin=$1
max=$2
sz=$(stat -c %s "$bin")
if [ "$sz" -gt "$max" ]; then
    echo "ERROR: $bin is $sz bytes; the FujiNet cart needs it to end below \$F800 ($max bytes)" >&2
    exit 1
fi
echo "[coleco] image $sz of $max bytes (ends at \$$(printf '%04X' $((0x8000 + sz))))"
