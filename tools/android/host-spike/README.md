# Android Host API 与双核心对照

对照包 `org.openbgi.hostcompare` 使用正式版的游戏库。启动时可选 OpenBGI Android 或 OpenBGI 1.1，两核共享当前条目的配置、覆盖包和存档路径。正式包的构建见 [Android 构建](../README.md#构建)。

## 打包与回归

先构建两套 ARM64 核心，再用同一 SDK／NDK 环境打包：

```sh
sh tools/android/host-spike/package-compare.sh upstream-core bin/android bin/android-compare
```

`upstream-core/bin/android/` 应有 `libopenbgi-arm64.so`，`bin/android/arm64-v8a/` 应有 `libopenbgi.so`。脚本输出 `openbgi-host-compare-unsigned.apk`。分发测试包时使用现有对照包证书。

`package.sh` 可生成带合成样本的独立原型 `org.openbgi.hostspike`。传入相同的上游源码目录和单独的输出目录，用 `adb logcat -s OpenBGIHostSpike` 查看运行信息。

```sh
BGI_TEST_CJK_FONT=/path/to/NotoSansCJKjp-Regular.otf \
  sh tools/android/host-spike/test-storage.sh upstream-core
```

主机回归覆盖目录与镜像挂载、补丁、输入、字体、暂停和音频。可在命令末尾传入 ISO／UDF 样本。

## 宿主接口

[`src/host/android/`](../../../src/host/android/) 负责文件、画布、输入、AAudio、字体、时钟与消息框请求。Android 核的 FFmpeg 后端与脚本输入法尚未接入 1.1 宿主桥。
