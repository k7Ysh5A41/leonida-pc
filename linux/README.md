# leonidaCN K7 for PengVIn R4

Linux x86-64 · PengVIn 0.3.0 · ABI 1.4 · title 1.0.2.1

在 linux 目录执行以下命令。编译需要 GCC、glibc 和 OpenSSL 3 开发文件，安装使用 Python 3.11 或更高版本。请先关闭游戏和启动器。

```sh
bash src/build.sh
bash Update.sh
```

已有 K7 Linux 版时，更新脚本只替换 leonidaCN.so 和 mod.toml。可指定 mods 目录，例如 `bash Update.sh "/path/to/mods"`。

首次安装请在编译后改用 `bash Install.sh "/path/to/PA"`。需自备 VODKA/mods/leonidaCN 下的 K7 资源和中文语言表。也可以将自己的 K7 压缩包路径作为第一个参数。仓库不含游戏或菜单资源。启用 Mods，进入自由活动后按 F4 或按住右摇杆键再按方向键右。日志位于 mods/leonidaCN/leonidaCN.log。

## R3

K7 的前 1024 字节状态与入口代码原本共享一页。R2 把该页设为只读可执行，首次脚本调用在偏移 0x877a 写入 0x130 时触发 SIGSEGV。R3 将状态移至独立可写、不可执行的数据页，重定位 656 处写入以及比较和递减各一处。只接受已校验的 K7 资源。

运行 `bash tests/run.sh "/path/to/mods/leonidaCN"` 可在临时副本上测试两种地址布局。测试在子进程单步执行出错的写入，检查目标值、语言表、热键和收藏。需要允许 x86 单步调试。测试不覆盖实际游戏 HUD、模型替换、动画与远距离传送。

Leonida Menu by AlexZero. PC port by wiktorekdev. Linux adaptation based on src/v06.c. PengVIn SDK from 9293224623de3e6800214d2cdaad20cc475cdb5d, see src/LICENSE.PengVIn.

## R4
已有 R3 时退出游戏和启动器，在解压目录运行 bash Update.sh 即可。保留原来的语言表和设置。
修正高地址布局下三个读取旧地址的位置，包括走路姿势崩溃记录中的返回点。显示文字时使用原有 language.json 补译纯文本及 HTML 标签内的独立文本。未匹配的动态短语保留原文。日志 R4 Chinese status=0 entries=4413 表示标准 K7 中文表已加载。实机复测项目为露西亚的走路姿势。
