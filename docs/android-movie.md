# Android 影片播放

常规影片使用 **OpenBGI Android** 核。内置 FFmpeg 可解码本地 MPEG、WMV、AVI、MP4 等影片，支持 MPEG-1/2、MPEG-4、H.264、WMV/VC-1 等视频编码，以及 AAC、MP2/MP3、WMA 等音频编码。点击画面或按 Esc、Enter 可跳过。网络源、DRM 和外部 Windows 滤镜不受支持。完整格式列表见 [FFmpeg 构建脚本](../tools/ci/ffmpeg-build.sh)。

`92 F0` 支持从游戏档案读取影片，含音轨时以混音器播放位置同步画面。BF_Movie 由引擎解码，`92 F1` 的 `0x10000`／`0x10001` 流式模式按需读取帧。相关实现见 [影片后端](../src/sys/movieav.c)和 [BF_Movie 格式](bfmovie.md)。

FFmpeg 8.1.3 采用 LGPL 2.1，许可证在 APK 的 `assets/licenses/FFmpeg-LGPLv2.1.txt`。配套源码的下载地址和摘要见 [依赖锁](../tools/ci/dependencies.json)。

`sh tools/ci/movie-check.sh /tmp/movie-check` 运行主机解码及 ASan／UBSan 测试。检查覆盖适配层，真机输出和片头需按游戏验证。
