# PiliPlus Dream Pro

PiliPlus-VR 的奇遇 Dream Pro 移植，基于 Monado 和应用内单 OpenXR 会话。

## r72

- 选片幕下的「动态光效」开关控制随画面变化的幕周光晕。
- 播放控制栏可直接切换「VR 模式」和「空间弹幕」。画面比例、投影格式和眼序仍在「视频」菜单内。
- 空间弹幕字号和描边缩到 r71 的 65%，360° 环绕半径从 2.55 米增至 4 米。

`flutter/` 为 Flutter 工程覆盖文件，`host/` 为原生宿主、打包脚本和测试，`inputs/` 含拼音词库源文件，`verification/` 含 Flutter 和渲染回归入口。

- [r72 构建与验收记录](docs/r72.md)
- [r71 → r72 源码差异](https://github.com/JZW5614/PiliPlus-DreamPro/compare/r71...r72)
- [许可证与来源](LICENSES/README.md)

这个版本公开移植源码和补丁。完整安装包仍依赖 r71 底包，其中继承组件的对应源码与分发许可待逐项确认。
