#!/bin/sh
# serial console helper: 检查串口权限后执行命令。
#
# 需要当前用户对串口设备有读写权限。推荐做法（二选一）：
#   - 把用户加入 dialout 组：sudo usermod -aG dialout $USER（重新登录生效）
#   - 或加一条 udev 规则把设备交给该组
# 设备路径可用 B8000_SERIAL_DEV 覆盖，默认 /dev/ttyACM0。
DEV=${B8000_SERIAL_DEV:-/dev/ttyACM0}
if [ ! -w "$DEV" ]; then
    echo "没有 $DEV 的写权限；把用户加入 dialout 组或配置 udev 规则后重试" >&2
    exit 1
fi
exec python3 "$(dirname "$0")/serial.py" "$@"
