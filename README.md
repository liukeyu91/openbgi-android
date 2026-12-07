# OpenBGI Android

简体中文 · [English](README.en.md)

BGI／Ethornell 视觉小说引擎 [OpenBGI](https://openbgi.net) 的 Android 移植。支持 Android 9 及以上的 ARM64 设备，游戏文件需自行准备。

注意，在1.0.4版本后，除了上游重大更新以及严重兼容性bug以外，本仓库暂停维护（除非我又有时间来维护）

## 开始使用

1. 从 [Releases](https://github.com/liukeyu91/openbgi-android/releases) 下载 APK。全功能包可原地读取游戏目录、ISO／UDF 镜像和 ZIP。SAF 包通过系统文件选择器复制导入游戏目录。
2. 在游戏库点「添加游戏」，选择包含 `system.arc`、`ipl._bp` 或本地化系统档案的游戏根目录，也可直接选择镜像或 ZIP。
3. 启动时选择 **OpenBGI Android** 或 **OpenBGI 1.1**。两核均支持 CP932（Windows-31J）、GBK、Big5 和 UTF-8。编码识别不准时，在「游戏设置」中预览并手动选择。

## 文档

- [操作、存档与汉化](docs/android.md)
- [游戏兼容性](docs/known-issues.md) · [提交兼容性反馈](docs/android-smoke-test.md)
- [Android 构建](tools/android/README.md) · [更新记录](CHANGELOG.md)

Android 移植由维护者与 Codex 协作开发。[上游源码](https://github.com/Cytlan/openbgi) · [上游致谢](https://github.com/Cytlan/openbgi/blob/75df65a2ae2bf0e2e8dc9c8f23546adc8d42de1c/README.md#special-thanks-and-honourable-mentions) · [GPL-2.0 许可证](LICENSE)
