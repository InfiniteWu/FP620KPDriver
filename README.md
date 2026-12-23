# FP620KPDriver

Jolimark FP-620K+ 24 针针式打印机的 Linux CUPS 驱动。

直接生成 ESC/P2K 图形命令，并可为纯文本使用打印机内置字库；支持 USB
状态回读，不依赖 foomatic 或 Ghostscript 的 `epson` 输出设备。

## 特性

- 180×180、360×180 dpi 图形模式
- 默认 `FP620K` 图形队列，360×180 单向打印，竖线笔直
- `FP620K-Text` 文本优先队列：纯文本走内置字库，4 字节 GB18030
  字符、非法 UTF-8 等自动回退图形模式
- 缺纸、离线状态回读
- Debian/Ubuntu `.deb` 和源码安装

## 安装

从 [Releases](https://github.com/InfiniteWu/FP620KPDriver/releases/latest)
下载 `.deb`：

```bash
sudo apt install ./printer-driver-fp620kp_*.deb
sudo fp620kp-setup --default
```

可选：设为默认打印机并打印校准页。

```bash
sudo fp620kp-setup --default --test
```

源码安装：

```bash
git clone git@github.com:InfiniteWu/FP620KPDriver.git
cd FP620KPDriver/linux
./install.sh
```

安装脚本和 `fp620kp-setup` 都会创建两个队列：默认图形队列 `FP620K`
和文本优先队列 `FP620K-Text`，默认选项为 A4、360×180 dpi、单向打印。

- `FP620K`：PDF、图片和文本都走图形光栅路径。
- `FP620K-Text`：`text/plain` 优先用内置字库直接输出；只有 ASCII
  可打印字符、CR/LF/TAB/FF 和 GB18030 编码为 1/2 字节的字符会走
  内置字库，其余字符自动回退到图形模式并记录日志。PDF/图片仍走图形路径。
  GUI 编辑器（如 FeatherPad）打印的是 PDF，不会走内置字库；请用
  `lp -d FP620K-Text 文本文件.txt` 以 `text/plain` 提交。

```bash
lp -d FP620K 文件.pdf
lp -d FP620K-Text 文本文件.txt
```

详细说明、字符边界、校准和故障排查见 [linux/README.md](linux/README.md)。

## 许可证

MIT，见 [LICENSE](LICENSE)。
