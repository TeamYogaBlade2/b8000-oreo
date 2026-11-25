import os, subprocess, re, shutil, sys

IMG='/tmp/opencode/dump44/system.img'
OUT='/tmp/opencode/cam44lib'
os.makedirs(OUT, exist_ok=True)
SKIP={'libc.so','libm.so','libdl.so','liblog.so','libstdc++.so'}
# seeds
shutil.copy('/tmp/opencode/camera44/camera.default.so', OUT+'/camera.default.so')
if not os.path.exists(OUT+'/libcam_platform.so'):
    subprocess.run(['debugfs','-R',f'dump /lib/libcam_platform.so {OUT}/libcam_platform.so',IMG],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
queue=['camera.default.so','libcam_platform.so']
seen=set()
def needed(path):
    try:
        o=subprocess.check_output(['readelf','-d',path],stderr=subprocess.DEVNULL).decode('utf-8','replace')
    except Exception:
        return []
    return re.findall(r'Shared library: \[(.*?)\]',o)
def dump(name):
    dst=os.path.join(OUT,name)
    if os.path.exists(dst): return True
    for d in ('/lib','/vendor/lib','/lib/hw','/vendor/lib/hw'):
        r=subprocess.run(['debugfs','-R',f'dump {d}/{name} {dst}',IMG],
                         stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        if os.path.exists(dst) and os.path.getsize(dst)>0:
            return True
    return False
while queue:
    n=queue.pop(0)
    if n in seen: continue
    seen.add(n)
    if n in SKIP:
        print('SKIP',n); continue
    p=os.path.join(OUT,n)
    if not os.path.exists(p):
        if not dump(n):
            print('MISSING',n); continue
        print('EXTRACT',n,os.path.getsize(p))
    for d in needed(p):
        if d not in seen:
            queue.append(d)
print('---- total',len([f for f in os.listdir(OUT) if f.endswith('.so')]))
