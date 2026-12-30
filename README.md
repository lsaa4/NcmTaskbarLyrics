# NcmTaskbarLyrics · 网易云任务栏歌词

[![Build](https://github.com/lsaa4/NcmTaskbarLyrics/actions/workflows/build.yml/badge.svg)](https://github.com/lsaa4/NcmTaskbarLyrics/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

专为 **Windows 11（完美适配 32px 顶部/底部任务栏）** 打造的纯原生 C++20 单文件任务栏歌词工具——**极简 Mac 菜单栏风**，零入侵网易云客户端，常驻内存仅约 **8~9 MB**。

## ✨ 核心特性

- **极简 Mac 菜单栏美学**：基于 Direct2D + DirectWrite + `UpdateLayeredWindow` 逐像素透明渲染，无黑框无闪烁，直接融入任务栏磨砂背景，自动跟随深色 / 浅色任务栏主题与高 DPI。
- **悬停播放控制胶囊**：平时只展示清爽的单行歌词（空白区域自动鼠标穿透不误触）；鼠标移上去后平滑展开半透明圆角胶囊与 `上一首 / 播放暂停 / 下一首` 按钮，点击**不抢夺当前窗口焦点**。
- **精准匹配网易云曲目**：优先读取网易云本地 `playingList` 精确匹配真实歌曲 ID（避免搜错翻唱/Live 版），自动拉取原版 LRC 歌词与中文翻译并缓存到本地。
- **智能任务栏避让 & 全屏隐身**：
  - 实时读取任务栏 `ReBarWindow32` 与 `TrayNotifyWnd` 坐标，支持靠右贴近托盘（Mac 经典位）/ 居中 / 靠左三种位置，不遮挡任务栏图标与系统托盘；
  - 检测到全屏视频或全屏游戏时自动隐藏，退出全屏立即恢复。
- **贴心交互**：
  - 切句 220ms 轻盈淡入上浮、超长歌词自动平滑跑马灯滚动；
  - 双击歌词快速唤起 / 最小化网易云音乐主窗口；
  - 右键歌词或系统托盘红白音符图标即可切换位置、中译显示、字号、宽度、开机自启动等设置。

## 🎮 常用操作

| 操作 | 功能 |
| --- | --- |
| **鼠标悬停** | 平滑展开圆角胶囊与 `⏮ / ⏯ / ⏭` 播放控制按钮 |
| **鼠标滚轮** | 进度前进 / 后退 2 秒（按住 `Ctrl` 精细微调 ±0.5 秒） |
| **双击歌词** | 唤起 / 最小化网易云音乐主窗口 |
| **右键歌词 / 托盘图标** | 打开完整设置菜单（位置、翻译、字号、宽度、开机自启、退出） |
| **左键单击托盘图标** | 一键隐藏 / 显示任务栏歌词 |

## ⏱️ 播放进度同步说明

1. **零入侵开箱即用**：网易云音乐 3.x 客户端原生暂未向 Windows SMTC 上报实时进度条。本工具默认在**每次切歌瞬间自动归零**并随播放 / 暂停同步走时；如首次启动时歌曲已播到一半或手动拖动过进度条，在任务栏歌词上**轻滚鼠标滚轮**即可瞬间对齐。
2. **无缝支持 SMTC 原生时间轴**：若为网易云安装了开源 SMTC 进度补全插件（如 `InfLink-rs`），或切换到其他上报时间轴的播放器，本工具会自动切换为 **SMTC 原生时间轴同步**，拖动进度条零延迟跟随。

## 🛠️ 本地编译与自动发布

### 本地编译（MinGW-W64 UCRT64 `g++`）

```bat
build.bat
```

编译后会生成独立的单文件 `NcmTaskbarLyrics.exe`（约 1 MB，静态链接运行时，无外部 DLL 依赖）。

### GitHub Actions 自动构建

- 每次推送到 `main` 分支都会自动编译并上传 `NcmTaskbarLyrics-win64` 构建产物。
- 推送 `v*` 标签（如 `git tag v1.0.0 && git push origin v1.0.0`）会自动创建 GitHub Release 并附带编译好的 `NcmTaskbarLyrics.exe`。

## 📄 开源协议

基于 [MIT License](LICENSE) 开源。
