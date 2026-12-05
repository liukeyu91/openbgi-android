# Android 构建与补丁工具

游戏导入、操作和存档见 [Android 使用指南](../../docs/android.md)。

## 构建

在 Linux x86-64 上使用 JDK 17、Make、CMake、Ninja、Python 3 和 [依赖锁](../ci/dependencies.json)指定的 Android SDK／NDK 与第三方库。也可使用 [CI 容器](../../docs/build-integrity.md#可复现构建)复现。

在仓库根目录执行：

```sh
sh tools/ci/android-deps.sh ../deps
sh tools/android/prepare-upstream.sh
SOURCE_DATE_EPOCH="$(git log -1 --format=%ct)" sh tools/ci/android-build.sh ../deps
```

从源码包构建时，若已有 `upstream-core/`，跳过准备上游源码的命令，并用发布提交的 Unix 时间戳设置 `SOURCE_DATE_EPOCH`。全功能包和 SAF 包的未签名 APK 位于 `bin/android-full/`。签名方法见 [正式签名](../../docs/build-integrity.md#正式签名)。

## 补丁体检

覆盖包可在根目录提供 `.openbgi/patch.json`，用于核对游戏和估算文字布局：

```json
{
  "target": {"product": "LovepicalPoppy", "engine": "1.680"},
  "encoding": "big5",
  "fontFamily": "Noto Sans CJK TC",
  "fontSize": 24,
  "textBoxWidth": 760
}
```

`target.bootSha256` 可填原游戏解压后的 `ipl._bp` 摘要。行宽估算需要同时提供 `fontSize` 和 `textBoxWidth`，排版以游戏内显示为准。

## 将安装器转成覆盖 ZIP

使用 Python 3.11 或更新版本。NSIS 需要 [7-Zip](https://www.7-zip.org/)，Inno Setup 需要 [innoextract](https://constexpr.org/innoextract/)。

```sh
python tools/translation-compat.py installer PatchSetup.exe --out patch.zip
```

若工具未找到对应游戏根目录，用 `--root` 指定安装器中的资源根。只有差分数据或需由安装过程生成资源的补丁，应先取得完整的覆盖文件。转换后在游戏的「汉化覆盖包」菜单导入 ZIP。

## 开发检查

- `make test` 运行引擎测试，`sh tools/android/tests/run-input-tests.sh` 检查输入与坐标映射。
- [Android 测试脚本](tests/)覆盖编码、指令兼容性、容器和文字修复。
- 字形比较需要本机 CJK 字体，例如 `BGI_TEST_CJK_FONT=/path/to/NotoSansCJKjp-Regular.otf`，然后运行 `make bin/test_androidfont` 和 `bin/test_androidfont`。
- [影片测试](../../docs/android-movie.md) · [原生崩溃符号化](../../docs/android-crashes.md)
