#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
python3 - "$@" <<'PY'
import os,sys,shutil,tempfile,tomllib,ctypes
from pathlib import Path as P
def xdg(name,default):
    return P(os.getenv('XDG_'+name+'_HOME') or P.home()/default)/'PengVIn'
cfg=xdg('CONFIG','.config')/'config.toml'
c=tomllib.loads(cfg.read_text()) if cfg.exists() else {}
locations=[c.get('title',{}).get('mods'),xdg('DATA','.local/share')/'mods']
locations += [p.get('title',{}).get('mods') for p in c.get('profile',{}).values()]
if len(sys.argv)>1:locations=[sys.argv[1]]
found=set()
for item in locations:
    if not item:continue
    d=P(item).expanduser()/'leonidaCN'
    if d.is_absolute() and all((d/x).is_file() for x in ['patch.bin','menu.so','leonidaCN.so']):
        found.add(d.resolve())
if len(found)!=1:
    print(*sorted(found),sep='\n')
    sys.exit('无法唯一确定已安装的 K7。请用 bash Update.sh "/完整路径/mods"')
d=found.pop()
with tempfile.TemporaryDirectory(dir=d,prefix='.k7-update-') as tmp:
    for name in ['leonidaCN.so','mod.toml']:
        shutil.copyfile(P('leonidaCN')/name,P(tmp)/name)
    ctypes.CDLL(str(P(tmp)/'leonidaCN.so')).pengvin_mod_entry
    for name in ['leonidaCN.so','mod.toml']:
        (P(tmp)/name).replace(d/name)
print('leonidaCN R4 OK',d)
PY
