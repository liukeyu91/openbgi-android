# Android 签名与构建验证

## 正式签名

全功能包和 SAF 包沿用已固定的证书。证书摘要见 [release-certificates.json](../tools/android/release-certificates.json)。持久密钥保存在工程外，并保留可恢复的离线副本。正式打包需提供 `OPENBGI_KEYSTORE`、`OPENBGI_KEY_ALIAS`，通过凭据管理器注入 `OPENBGI_STORE_PASS`。

构建好两套核心后，设置 `ANDROID_SDK_ROOT`、`ANDROID_NDK_HOME`，以及 `FREETYPE_SOURCE`、`OGG_SOURCE`、`VORBIS_SOURCE`、`FFMPEG_SOURCE`。在仓库根目录打包：

```sh
sh tools/android/host-spike/package-compare.sh upstream-core bin/android bin/android-full full
sh tools/android/host-spike/package-compare.sh upstream-core bin/android bin/android-saf saf
```

Windows 可用 [Invoke-AndroidPackage.ps1](../tools/android/Invoke-AndroidPackage.ps1)向 WSL 打包脚本传递凭据。`release.credential.xml` 绑定当前 Windows 用户。分叉项目用自己的证书时，需要设置 `OPENBGI_EXPECTED_CERT_SHA256`。

## 可复现构建

CI 使用固定 Linux x86-64 环境与 [依赖锁](../tools/ci/dependencies.json)，在两个路径重建同一提交及其上游核心。它比较原生库、DEX、符号与未签名 APK，结果写入 `reproducibility.json`。

```sh
docker build -t openbgi-build -f tools/ci/Dockerfile .
mkdir -p ../deps ../reproduction
docker run --rm -v "$PWD:/src:ro" -v "$PWD/../deps:/deps" openbgi-build sh tools/ci/android-deps.sh /deps
docker run --rm -v "$PWD:/src:ro" -v "$PWD/../deps:/deps:ro" -v "$PWD/../reproduction:/reproduction" openbgi-build python3 tools/ci/reproduce.py /reproduction /deps
```

## 内存检查

`make sanitizer-test CC=clang` 运行 ASan 和 UBSan。CI 还检查 Android ELF 的栈保护、FORTIFY、RELRO／NOW、不可执行栈和 sanitizer 运行库依赖，结果写入 `hardening.json`。正式签名在 CI 之外完成。
