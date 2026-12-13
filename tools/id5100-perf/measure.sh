#!/bin/zsh
# measure.sh LABEL SECONDS [play-main args...]: run play-main --stats on the bench head, log to LABEL.log
set -u
label=$1; secs=$2; shift 2
cd /Users/turnrye/.claude/jobs/271dddd2/tmp/uiperf
timeout -s INT $secs uv run --quiet --with pyserial python3 -u \
  /Users/turnrye/.claude/jobs/271dddd2/tmp/sweep/platform/drivers/id5100_link/id5100_link.py \
  play-main /dev/cu.usbserial-A603NJ5K --stats "$@" > $label.log 2>&1
echo "exit $?"
grep -c STATS $label.log
