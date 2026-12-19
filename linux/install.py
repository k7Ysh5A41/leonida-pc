import os,sys,tomllib,tempfile,shutil,struct,hashlib,ctypes,subprocess
from pathlib import Path as P
home=P.home()
def xdg(name,default):
    return P(os.getenv("XDG_"+name+"_HOME") or home/default)/"PengVIn"
cfg=xdg("CONFIG",".config")/"config.toml"
conf=tomllib.loads(cfg.read_text()) if cfg.is_file() else {}
target=conf.get("title",{}).get("mods") or xdg("DATA",".local/share")/"mods"
mods=P(sys.argv[2] if len(sys.argv)>2 else target).expanduser()
if not mods.is_absolute():sys.exit("Mods 路径请使用绝对路径，作为第二个参数传入。")
suffix="_by_k7Ysh5A_41"
def child(p,*names):
    if p.is_dir():
        actual={x.name.casefold():x for x in p.iterdir()}
        for n in names:
            if n.casefold() in actual:return actual[n.casefold()]
    return p/names[0]
games=[]
if conf.get("game"):games.append(P(conf["game"]).expanduser())
for path in ("/run/media/*/Windows10/PA","/run/media/Windows10/PA","/media/*/Windows10/PA","/mnt/Windows10/PA"):
    games.extend(P("/").glob(path[1:]))
try:
    games.extend(P(x)/"PA" for x in subprocess.check_output(["findmnt","-rn","-S","LABEL=Windows10","-o","TARGET"],text=True,stderr=subprocess.DEVNULL).splitlines())
except (OSError,subprocess.CalledProcessError):pass
if len(sys.argv)>1:
    arg=P(sys.argv[1]).expanduser().resolve()
    games=[arg]
else:
    games.extend([P.cwd(),P.cwd().parent,home/"Downloads"])

checks={'lhm.bin': 'b71213927036426ce619e41551cbfbe2ef182213879b2afbbb876a0cbac613ad', 'menu.so': '25a10ac25e0da102a5dabb75e4cc10f84db4b9fea51515f01c38c3a915804608', 'anims.bin': '862ea2eed6e8f2efe1890adc7eb9870e73ab220689ef4e434264f20aee51ae4a', 'spawn.bin': '7124b53233126a005fb1f18cb0267f48a8a84dcf1cfac6e47e6de6b4bdb8552d', 'data.bin': '14233615857e7177c689d54be8d04560bb975bf8bba35b360f74b288d8fe04f1', 'patch.bin': 'ae60b5a57e6c1620d831d35ae470c6175be8face1a43a54b78704503d11e2a1c'}
import zipfile
lang='data/leonida/lang/language.json'
needed=[*checks,lang]
def locate():
    for game in games:
        source=child(child(child(game,"VODKA"),"mods"),"leonidaCN")
        for p in [source,game]:
            if all((p/name).is_file() for name in needed):
                return p,{name:(p/name).read_bytes() for name in needed}
        z=game if game.suffix.lower()=='.zip' else game/'leonidaCN.zip'
        if z.is_file():
            with zipfile.ZipFile(z) as archive:
                entries={i.filename.lower():i for i in archive.infolist()}
                for prefix in ['vodka/mods/leonidacn/','leonidacn/','']:
                    if all(prefix+x.lower() in entries and entries[prefix+x.lower()].file_size<10*1024*1024 for x in needed):
                        return z,{x:archive.read(entries[prefix+x.lower()]) for x in needed}
    sys.exit('请先用 Dolphin 打开 Windows10 分区，或将原版 leonidaCN.zip 放在 Install.sh 旁边。也可执行 bash Install.sh "/实际路径/PA"')
src,resources=locate()
for name,digest in checks.items():
    if hashlib.sha256(resources[name]).hexdigest()!=digest:sys.exit("不是指定的 K7 资源，已停止安装 "+name)
if not resources[lang]:sys.exit("中文文件为空")
dest=mods/'leonidaCN'
if len(os.fsencode(dest))>180:sys.exit("请为 PV 选择较短的 Mods 路径。")
if dest.is_symlink() or (dest.exists() and not (dest/'.k7-pv').is_file()):sys.exit('已有同名目录，未覆盖 '+str(dest))
if any(dest.resolve().is_relative_to(g.resolve()) for g in games if (g/'VODKA').is_dir()):sys.exit("请在 PV 选择 SteamOS 本地 Mods 目录。")
mods.mkdir(parents=True,exist_ok=True)
print('K7 来源',src)
with tempfile.TemporaryDirectory(dir=mods,prefix='.k7-') as tmp:
    d=P(tmp)/'new'
    shutil.copytree('leonidaCN',d)
    (d/'.k7-pv').touch()
    if dest.exists() and (dest/'data').is_dir():
        shutil.copytree(dest/'data',d/'data',dirs_exist_ok=True)
    for name,b in resources.items():
        p=d/name;p.parent.mkdir(exist_ok=True,parents=True);p.write_bytes(b)
    state=P('data/leonida/config/favorites.cfg')
    if src.is_dir() and (src/state).is_file() and not (d/state).exists() and (src/state).stat().st_size<=6416:
        (d/state).parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(src/state,d/state)
    lib=ctypes.CDLL(str(d/'leonidaCN.so'));lib.pengvin_mod_entry
    old=P(tmp)/'old'
    if dest.exists():dest.rename(old)
    try:d.rename(dest)
    except BaseException:
        if old.exists():old.rename(dest)
        raise
print('安装完成',dest)
print('在 PengVIn 的 Mods 确认启用 leonidaCN，进入自由活动后按 F4。')
