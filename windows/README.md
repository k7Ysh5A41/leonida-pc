# Leonida Menu v0.7 · leonidaCN K7 daily

Windows x64 / VODKA 中文日用版。菜单作者 AlexZero，PC 移植基于 wiktorekdev 的工作。

## 更新中文表

退出游戏。已有 K7 的用户先备份原语言表，再把本目录的 language.json 复制到以下位置：

```text
C:\PA\VODKA\mods\leonidaCN\data\leonida\lang\language.json
```

进入自由活动后按 F4，小键盘开启 NumLock。标准中文表在 leonidaCN.log 中对应 `Language loaded: 4413 entries`。

## 从已有 K7 安装生成压缩包

在本目录用 Python 3 执行：

```powershell
py -3 package.py "C:\PA" "leonidaCN-K7.zip"
```

脚本按 K7.sha256 验证本地 leonidaCN.dll 和六个资源文件，再与本目录中文表一起打包。输出路径必须是新文件。不会写入游戏目录或收集存档、日志、个人设置。

当前 Windows 包未提供 DLL 对应的 C/C++ 源码。此脚本只负责校验和打包，无法从零编译 Windows DLL。PengVIn 的 Linux 插件源码在 [linux](../linux/)。
