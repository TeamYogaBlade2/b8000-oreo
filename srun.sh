#!/bin/sh
# serial console helper: fix device permissions, then run the command
echo aa | sudo -S chmod 666 /dev/ttyACM0 2>/dev/null
exec python3 "$(dirname "$0")/serial.py" "$@"
