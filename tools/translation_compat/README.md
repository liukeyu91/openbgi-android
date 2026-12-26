# 离线汉化转换

用电脑检查汉化包或生成可用于 OpenBGI 的覆盖文件。Android 可直接处理已识别的补丁。相关操作见 [Android 使用指南](../../docs/android.md#汉化补丁)。

| 格式 | 读取方式 |
|---|---|
| `bgi-arc` | PackFile／BURIKO ARC20，保留原生压缩数据 |
| `evb-external`、`evb-pe` | 读取外部 EVB 文件或 EXE 内嵌资源 |
| `cpk-v2` | 使用配套密钥读取 Camellia/EAX＋zlib 资源 |

## 使用

需要 Python 3.11 或更新版本。CPK 转换另需 `cryptography`。在仓库根目录运行：

```sh
python tools/translation-compat.py inspect /path/to/game --report inspection.json
python tools/translation-compat.py plan /path/to/game --profile tools/translation_compat/profiles/makinghd-opening.json --report plan.json
python tools/translation-compat.py convert /path/to/game --profile tools/translation_compat/profiles/makinghd-opening.json --out /path/to/converted
```

输出目录须位于游戏目录之外，且父目录须已存在。转换完成后，将输出合并到独立游戏副本，并按 `openbgi-translation-manifest.json` 里的建议设置编码和引擎。

EVB 的 aPLib 载荷需要单独的 Python 环境。在该环境安装 `aplib==0.8`，转换时传入 `--aplib-python /path/to/decoder/python`。

## 补丁配置

查看 [现有配置](profiles/)。`select` 和 `exclude` 按不区分大小写的通配符筛选资源。多个来源含同名文件时，从较低优先级来源显式排除旧文件。内嵌 EVB 有多处有效候选时，可用 `base_offset` 指定已核实的位置。

转换仅输出资源，Windows DLL 逻辑和未知字符映射需另行适配。格式参考见 [EVB](https://github.com/mos9527/evbunpack/tree/ee7b647acf2a46617b0c448dfa83d63132ea917b)与 [Crypto++ EAX](https://github.com/weidai11/cryptopp/blob/master/eax.cpp)。

可选的来源字段 `sha256` 为已验证载体本身的 64 位十六进制 SHA-256。带锚配置仅在对应文件内容匹配时启用：Android 不匹配时继续尝试通用资源导入，但不自动套用该配置的编码、引擎或字体；Python 显式指定此配置时不匹配会拒绝计划/转换。摘要只在导入或转换计划阶段核验，不在每次游戏启动时扫完整载体。未配置 SHA-256 的旧配置保留原行为。

```sh
python -m unittest discover -s tools/translation_compat/tests -v
```
