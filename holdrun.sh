#!/system/bin/sh
# Wait for the launcher to hold at a valid gralloc handle, then start gdbserver.
setprop b8000.hold 1
logcat -c
logcat -v time > /data/local/tmp/hold5.log &
LOGPID=$!
am force-stop com.android.launcher
sleep 1
am start -n com.android.launcher/com.android.launcher2.Launcher
L=""
i=0
while [ $i -lt 120 ]; do
  L=$(grep -m1 "HOLD handle" /data/local/tmp/hold5.log 2>/dev/null)
  if [ -n "$L" ]; then break; fi
  sleep 0.5
  i=$((i+1))
done
PID=$(echo "$L" | sed 's/.*pid=\([0-9]*\).*/\1/')
ADDR=$(echo "$L" | sed 's/.*handle=\(0x[0-9a-f]*\).*/\1/')
echo "FOUND pid=$PID addr=$ADDR" > /data/local/tmp/found.txt
gdbserver --attach :5039 $PID > /data/local/tmp/gdbsrv5.log 2>&1 &
sleep 120
kill $LOGPID 2>/dev/null
