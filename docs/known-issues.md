# Game compatibility

以下为移植版的电脑端测试，真机结果单独注明。1.0.3 真机与跨核心读档待验证。

Tests use desktop builds of the port's cores unless marked as device tests.

| Game | Product name | Engine version | Status |
|---|---|---|---|
| Fureraba HD (Simplified Chinese) | `FriendToLoverHD` | 1.616 | Android core load and backlog passed in an older Android device test. 1.1 untested. |
| Kanojo Step (Simplified Chinese) | `KanojoStep` | 1.636 | Android core prologue and loading passed in an older Android device test. 1.1 untested. |
| Making Lovers HD (Japanese) | `MakingLoversFullHD` | 1.659.8 | Android core opening and quick save/load passed in an older desktop test. 1.1 untested. |
| Making Lovers HD (Simplified Chinese) | `MakingLoversFullHD` | 1.659.8 | Playable through the opening scenes on both cores. |
| Lovepical Poppy (Simplified Chinese) | `LovepicalPoppy` | 1.680 | Playable through the opening scenes on both cores. |
| Lovepical Poppy (Traditional Chinese) | `LovepicalPoppy` | 1.680 | Playable through the opening scenes on 1.1 and an older Android core build. |
| Lovepical Poppy (English) | `LovepicalPoppy` | 1.680 | Reached the opening scenes on an older Android core build. 1.1 exits before the title on automatic startup. A manual product name worked in the desktop test. |

*Playable* follows upstream usage and can indicate incomplete gameplay testing. [Upstream desktop results](https://github.com/Cytlan/openbgi/blob/75df65a2ae2bf0e2e8dc9c8f23546adc8d42de1c/README.md#games) · [Report a result](android-smoke-test.md)

## 已知限制 / Known limits

- ZIP 支持 Stored、Deflate 和 ZIP64。加密条目及 BZIP2、LZMA 等压缩方式无法读取。单个 Deflate 条目的解压上限为 256 MiB。 / ZIP supports Stored, Deflate, and ZIP64. Encrypted entries and other compression methods are unsupported. Each Deflate entry can expand to at most 256 MiB.
- Windows DLL 逻辑和未知字表需按补丁适配。 / Windows DLL behavior and unknown character mappings require patch-specific support.
- 常规影片使用 Android 核的 FFmpeg 后端。 / Use the Android core for regular video playback. [影片支持 / Movie support](android-movie.md)
- 静态检查覆盖可读取的 `._bp` 指令。动态加载和实际剧情需运行验证。 / The static check covers readable instructions in `._bp` files. Dynamic loading and story routes need runtime testing.
