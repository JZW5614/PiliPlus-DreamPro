# 许可证与来源

- `flutter/` 的覆盖文件基于 GPL-3.0 的 [PiliPlus](https://github.com/bggRGjQaUbCoE/PiliPlus) 和 [PiliPlus-VR](https://github.com/ieloa/PiliPlus-VR)。PiliPlus-VR 的公开参考版本为 [`40a696c`](https://github.com/ieloa/PiliPlus-VR/commit/40a696cf0c43020b01aa65f05de9d5c1492dbb42)。许可全文见 [GPL-3.0](GPL-3.0-only.txt)。
- Dream Pro 原生宿主各文件保留 SPDX 标识。带 `AGPL-3.0-only` 标识的文件适用 [AGPL-3.0](AGPL-3.0-only.txt)。SXR 适配源自 [Thru3D Media Player](https://github.com/zerochocobo/Thru3D-Media-Player) 和 [Dream Pro 透视适配](https://github.com/JZW5614/Thru3D-Media-Player-for-dream-pro/commit/8b3d922a6022a5e4039b0032e1325f2f372916f6)，许可保存在 [`host/sxr/LICENSE`](../host/sxr/LICENSE)。
- 动态光效移植自 GPL-3.0 的 Lumi。VR 双眼采样和空间弹幕参考了 GPL-3.0 的 ABPlayer。具体提交、文件和移植范围见 [上游实现记录](../host/UPSTREAM.md)。
- 拼音词库来自 AOSP PinyinIME [镜像提交 `28459bf`](https://github.com/allwinner-ics/platform_packages_inputmethods_PinyinIME/tree/28459bf721cde0e85f4b3ffde37d63ad32056e46)。原始数据在 `inputs/pinyin/`，转换脚本在 `host/build_r62.py`，许可和署名见 [Apache-2.0 通告](pinyin-NOTICE.txt)。

完整 APK 还包含从 r71 底包沿用的二进制和资源。公开分发 APK 前，仍需核对这些条目的编译输入、对应源码和再分发许可，包括 `libmpv.so`、`libp5m-vr.so` 与 `libpica-touch.so`。
