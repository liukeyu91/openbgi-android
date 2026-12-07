# OpenBGI Android

[简体中文](README.md) · English

An Android port of [OpenBGI](https://openbgi.net), a BGI/Ethornell visual novel engine. Requires an ARM64 device running Android 9 or later. Bring your own game files.

Please note that starting from version 1.0.4, this repository is no longer actively maintained, except for major upstream updates and critical compatibility bug fixes (unless I have time to resume maintenance).

## Getting started

1. Download an APK from [Releases](https://github.com/liukeyu91/openbgi-android/releases). The full APK reads game folders, ISO/UDF images, and ZIP archives in place. The SAF APK imports game folders through the Android file picker.
2. Select **Add game** and choose the folder containing `system.arc`, `ipl._bp`, or the localized system archives. In the full APK, you can also select an image or ZIP.
3. At launch, choose **OpenBGI Android** or **OpenBGI 1.1**. Both support CP932 (Windows-31J), GBK, Big5, and UTF-8. Use the preview in **Game settings** if you need to choose the encoding manually.

## Documentation

- [Controls, saves, and translation patches](docs/android.md) (Chinese)
- [Game compatibility](docs/known-issues.md) · [Report a compatibility result](docs/android-smoke-test.md)
- [Android build guide](tools/android/README.md) (Chinese) · [Changelog](CHANGELOG.en.md)

The maintainer develops the Android port with Codex. [Upstream source](https://github.com/Cytlan/openbgi) · [Upstream credits](https://github.com/Cytlan/openbgi/blob/75df65a2ae2bf0e2e8dc9c8f23546adc8d42de1c/README.md#special-thanks-and-honourable-mentions) · [GPL-2.0 license](LICENSE)
