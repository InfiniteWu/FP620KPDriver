# Jolimark FP-620K+ Linux CUPS 驱动

面向 Jolimark FP-620K+ 24 针针式打印机的 Linux 驱动，直接生成打印机固件使用的
ESC/P2K 命令，带 USB 状态回读，不依赖 foomatic 或 Ghostscript 的 `epson`
输出设备。除图形光栅路径外，还提供面向纯文本的内置字库字符模式。

## 架构

```
应用 (PDF/PS/图片)                     应用 (UTF-8 纯文本)
   │                                      │
   ▼                                      ▼
CUPS  pdftoraster → CUPS raster      texttofp620kp（FP620K-Text 队列）
   │                                      ├─ 字符在安全边界内 → 内置字库字符流
   ▼                                      └─ 否则 WARNING → cupsfilter 图形回退
rastertofp620kp                          （jolimark-fp620kp.ppd 链路）
   │                                      │
   └──────────────┬───────────────────────┘
                  ▼
        fp620kp backend        写 /dev/usb/lp0，轮询 LPGETSTATUS
                  │
                  ▼
        USB Printer Class (usblp)
```

| 组件 | 路径 | 作用 |
| --- | --- | --- |
| `src/rastertofp620kp.c` | `/usr/lib/cups/filter/rastertofp620kp` | CUPS raster → ESC/P2K 图形 |
| `src/texttofp620kp.c` | `/usr/lib/cups/filter/texttofp620kp` | UTF-8 纯文本 → 内置字库字符流，必要时回退图形 |
| `src/fp620kp-text.h`、`src/fp620kp-text-common.c` | 编入 filter 与 CLI | 共用的 UTF-8 校验、GB18030 边界判断和 ESC/P2K 字符流生成 |
| `src/fp620kp-text.c` | `/usr/bin/fp620kp-text` | 校验与字符流预览 CLI |
| `src/fp620kp-backend.c` | `/usr/lib/cups/backend/fp620kp` | USB 传输 + 状态回读 |
| `jolimark-fp620kp.ppd` | `/usr/share/cups/model/` | 图形队列的纸型、分辨率、默认选项 |
| `jolimark-fp620kp-text.ppd` | `/usr/share/cups/model/` | 文本优先队列的 PPD（`text/plain` 走 `texttofp620kp`） |

后端必须以 `0700 root:root` 安装。CUPS 只对“非全局可执行”的后端使用 root 权限，
这样才能打开 `/dev/usb/lp0` 并调用 `LPGETSTATUS`。

## 双队列与自动回退

安装脚本会创建两个共用同一 USB 设备的队列：

| 队列 | PPD | 默认用途 |
| --- | --- | --- |
| `FP620K`（默认） | `jolimark-fp620kp.ppd` | PDF、图片、纯文本全部走图形光栅路径 |
| `FP620K-Text` | `jolimark-fp620kp-text.ppd` | `text/plain` 优先走内置字库；不支持的文本自动回退图形 |

`jolimark-fp620kp-text.ppd` 同时写入旧的 `*cupsFilter`（raster →
`rastertofp620kp`）和 CUPS 1.5+ 的 `*cupsFilter2`：

```
*cupsFilter2: "application/vnd.cups-raster application/vnd.fp620kp 100 rastertofp620kp"
*cupsFilter2: "text/plain application/vnd.fp620kp 10 texttofp620kp"
```

因此 CUPS 2.4 会把纯文本直接交给 `texttofp620kp`，PDF/PostScript/图片仍先由
CUPS 光栅化成 `application/vnd.cups-raster` 再交给 `rastertofp620kp`；旧式
`*cupsFilter` 保持对旧 CUPS 的兼容。`FP620K-Text` 上的 PDF/图片作业不受影响。

`texttofp620kp` 在输出任何字节前先整份校验输入：

- 输入统一按 **UTF-8** 处理，由本驱动在主机端转码为 GB18030 后发送给打印机，
  不会直接发送 UTF-8 字节；旧式 GBK/GB18030 文件需先转为 UTF-8。
- 全部字符都能安全使用字符模式时，直接输出 ESC/P2K 字符流，filter 向 stderr
  输出 `INFO: texttofp620kp: printed with built-in fonts (...)`（CUPS 默认
  `LogLevel warn` 不记录 INFO；调到 `info`/`debug` 后可见）。
- 任一字符越界时，整份作业不发送任何字符流，filter 输出
  `WARNING: texttofp620kp: built-in font mode cannot print this text: ...; falling back to raster graphics`，
  CUPS 在默认 `LogLevel warn` 下会把该警告写入 `/var/log/cups/error_log` 并显示在
  作业状态中。随后调用 `cupsfilter` 以 `jolimark-fp620kp.ppd` 的图形链
  （`texttopdf → pdftopdf → gstoraster → rastertofp620kp`）输出，成功后 filter
  输出 `INFO: texttofp620kp: printed via raster graphics fallback`（同样需
  `LogLevel info` 才写入日志）。作业不会中断，但图形回退比内置字库慢。

## 内置字库字符边界

只接受下列字符，其余整份拒绝：

| 输入 | 处理 |
| --- | --- |
| ASCII 可打印字符 `0x20`–`0x7E` | 1 字节直接输出 |
| `CR`、`LF` | 统一规范化为 CRLF，`CR LF` 视为一次换行 |
| `TAB` | 按 8 列制表位展开为空格；双字节字符占 2 列 |
| `FF` | 换页；输出末尾若尚无 `FF` 会自动补 `FF` |
| GB18030 编码长度为 **1 或 2 字节**的字符 | 转为 GB18030 1/2 字节发送（如 `中` = `D6 D0`、`€` = `A2 E3`、`①` = `A2 D9`） |
| 4 字节 GB18030 字符 | **一律拒绝并回退图形**：包括 CJK 扩展区汉字、emoji、半角片假名、`U+FEFF`（非开头处）等 |
| 非法 UTF-8、NUL、其他控制字符（含 `0x7F`、C1 控制码） | **一律拒绝并回退图形** |

补充规则：

- 开头的 UTF-8 BOM（`EF BB BF`）会被剥离；中段 `U+FEFF` 按 4 字节 GB18030
  字符拒绝。
- 空输入或仅 BOM 输入不产生任何字节。
- 字符模式初始化序列为 `ESC @` → `ESC U n` → `ESC 2` → `ESC x 1` → `FS &`；
  `n` 跟随 `PrintDirection`（默认 `Unidirectional` 即 `n=1`）；末尾发送 `FF`
  （如需要）和 `ESC @`。
- 校验模块、filter 与 CLI 使用同一份实现（`fp620kp-text-common.c`），不会出现
  CLI 判定可用、filter 却输出不同结果的情况。

### 为什么所有 4 字节字符都直接拒绝

实机测试（FP-620K+，内置字库字符模式）确认：只要发送任一 GB18030 4 字节字符，
打印机会打印错误字形和实心黑块，吞掉后续字符（例如测试行尾的 `]`），并使
同一行后续 ASCII 也变成黑块。`ESC x 1`、`FS &`、`ESC k 0`、`ESC 2` 都无法把
字符集状态复位；2 字节 GBK 字符（如 `中`、`①`、全角空格）可以重新对齐宽度，
但已经产生的污染会跨行残留。因此驱动不做复位尝试、白名单或实验性输出，而是
在发送任何字节前整份校验，任何越界字符一律走图形回退。

### 校验与预览 CLI

```bash
printf '中文测试\n' | fp620kp-text --check       # 退出码 0：可用内置字库
printf 'Hello 😀\n' | fp620kp-text --check      # 退出码 1：需回退图形
printf '中文测试\n' | fp620kp-text --emit       # 输出实际 ESC/P2K 字符流
fp620kp-text --emit --verbose notes.txt > out.esc
```

`fp620kp-text` 支持多个文件参数（`-` 或省略表示标准输入）。`--check` 打印
统计信息；`--emit` 把字符流写到标准输出，`--verbose` 同时向标准错误打印统计。
退出码 `0` 表示可使用内置字库，`1` 表示需要图形回退或文件读取失败，`2` 表示
选项错误。回退原因会带行号、显示列号、字节偏移、Unicode 码点和 UTF-8/GB18030
字节，例如：

```
4-byte-gb18030-test.txt: FALLBACK: character needs a 4-byte GB18030 encoding; built-in font mode supports only ASCII and 1/2-byte GB18030 characters (line 3, column 5, byte 21, U+1F600, UTF-8 F0 9F 98 80) (GB18030 94 39 FC 36)
```

回退问题排查时可打开详细日志：

```bash
# 仅用于本地调试；CUPS 队列作业需把环境变量传给服务或直接运行 filter 测试
FP620K_TEXT_DEBUG=1 CUPS_FILTER_VERBOSE=1 /usr/lib/cups/filter/texttofp620kp ...
```

支持 `FP620K_FALLBACK_PPD` 覆盖回退 PPD、`FP620K_CUPSFILTER` 覆盖 `cupsfilter`
命令路径；正常安装使用默认值即可。固定字体模式下页面纸型、分辨率和字体大小
选项不参与字符流排版；需要精确版面时请使用 `FP620K` 图形队列或打印 PDF。

## 硬件与协议

| 项目 | 结果 |
| --- | --- |
| USB ID | `1ba0:112e` Jolimark USBPrinter |
| USB 接口 | Printer Class 7 / SubClass 1 / Protocol 2（双向） |
| 内核驱动 | `usblp`，设备节点 `/dev/usb/lp0` |
| IEEE-1284 ID | `MFG:Jolimark;CMD:ESC/P2K;MDL:FP-620K+;...` |
| 打印语言 | ESC/P2K（ESC/P2 超集，24 针） |
| 图形命令 | `ESC *` 模式 `0x27`(39)=180×180 dpi、`0x28`(40)=360×180 dpi |
| 360×180 | 同一 `ESC * 0x28`，24 行/带、单遍，横向 360 dpi、纵向 180 dpi |
| 打印方向 | `ESC U 1`=单向、`ESC U 0`=双向；默认单向 |
| 图形数据 | 每列 3 字节，对应 24 根针，MSB 在上 |
| 进纸 | `ESC J n`（1/180 英寸）、`CR`、`FF` |
| 内置字库 | 字符模式初始化 `ESC @`、`ESC U n`、`ESC 2`、`ESC x 1`、`FS &`；支持 ASCII 和 1/2 字节 GB18030 字符，4 字节字符不可安全使用 |

Windows 驱动 `FP620KP.GPD` 中 180×180 dpi 的 `CmdSendBlockData` 就是
`<1B>*'`，与本驱动生成的数据一致；未发现私有压缩或加密格式。

## 构建与安装

依赖：

```bash
sudo apt install build-essential libcups2-dev cups cups-filters ghostscript \
    dpkg-dev debhelper
```

安装（会提示输入 sudo 密码）：

```bash
cd linux
./install.sh              # 安装并创建 FP620K 与 FP620K-Text 队列
./install.sh --test       # 安装后立即向 FP620K 打印校准页
```

脚本会编译并安装两个 filter、backend、两个 PPD 和 `fp620kp-text`，然后把两个
队列都指向 `fp620kp:/dev/usb/lp0`，默认队列仍为 `FP620K`。可用环境变量覆盖
队列名和设备节点（sudo 重入时会保留这些变量）：

```bash
PRINTER_NAME=FP620K2 FP620K_DEVICE=/dev/usb/lp1 ./install.sh
TEXT_PRINTER_NAME=FP620K2-T FP620K_DEVICE=/dev/usb/lp1 ./install.sh
```

卸载（同时删除两个队列和全部驱动文件）：

```bash
./install.sh --uninstall
```

## Debian / Ubuntu 安装包

仓库提供 `.deb` 安装包，适合 Ubuntu/Debian 用户：

```bash
sudo apt install ./printer-driver-fp620kp_0.1.3_amd64.deb
sudo fp620kp-setup                     # 创建或更新 FP620K 与 FP620K-Text 队列
sudo fp620kp-setup --default --test    # 设 FP620K 为默认并打印校准页
```

`fp620kp-setup` 默认查找 `/dev/usb/lp0`，也可以用 `--device /dev/usb/lp1`
指定其他节点；用 `--name`、`--text-name` 修改队列名。包安装驱动和 PPD，但不会
自动修改打印队列，避免升级或卸载时破坏已有配置。安装后调用 `sudo fp620kp-setup`
即可更新两个队列。

卸载：

```bash
sudo apt remove printer-driver-fp620kp
sudo lpadmin -x FP620K             # 如不再需要这两个队列
sudo lpadmin -x FP620K-Text
```

## 发布

在 `linux/` 下执行：

```bash
make release
```

会在仓库根目录的 `release/` 生成：

- `printer-driver-fp620kp_<version>_<arch>.deb`
- `fp620kp-linux-<version>.tar.gz`
- `SHA256SUMS`
- `.buildinfo` / `.changes`

`.deb` 里的二进制依赖构建环境。比如在 Ubuntu 26.04 上构建会依赖
`libcups2t64`，不能直接装到仍使用 `libcups2` 的 Ubuntu 24.04。要给较旧的
Ubuntu/Debian 使用，请在目标发行版的容器或虚拟机里构建，或者让对方用源码包。

也可以只构建 Debian 包：

```bash
make deb
```

发布前请把 `debian/control` 和 `debian/changelog` 中的维护者姓名/邮箱改成
自己的；版本号同时写在 `debian/changelog` 和 `release.sh` 的默认值里（当前
`0.1.3`）。源码使用 MIT 许可证，见 `LICENSE`。

## 打印

```bash
lp -d FP620K 文件.pdf                                  # 默认 360×180、单向
lp -d FP620K -o Resolution=180x180dpi 文件.pdf         # 最快，草稿
lp -d FP620K -o PrintDirection=Bidirectional 文件.pdf  # 双向，速度略快
lp -d FP620K-Text 文本.txt                              # 纯文本优先内置字库
lp -d FP620K-Text 文件.pdf                              # 仍走图形光栅路径
lpstat -p FP620K -l
lpstat -p FP620K-Text -l
```

默认 A4、360×180 dpi、单向、1-bit 黑白；PPD 只提供 `360x180dpi` 和
`180x180dpi` 两种输出分辨率。图形路径中 PDF 的中文由主机端 Ghostscript
光栅化，不依赖打印机的内置字库；`FP620K-Text` 中的安全纯文本由主机端转码为
GB18030 后使用打印机内置字库，越界字符自动回退图形路径。

**注意：内置字库只处理以 `text/plain` 提交的作业。** FeatherPad 等 GUI 编辑器
的“打印”由 Qt/GTK 生成 PDF（`application/pdf`）再提交，即使目标选
`FP620K-Text` 也会走 `pdftoraster → rastertofp620kp` 图形路径，不会使用内置
字库。要使用内置字库，请用 `lp -d FP620K-Text 文本.txt` 或其它直接提交
`text/plain` 的方式。

查看内置字库判定和作业日志（日志可能需要 root 权限）：

```bash
fp620kp-text --check 文本.txt
sudo grep -E 'texttofp620kp|rastertofp620kp' /var/log/cups/error_log | tail
```

CUPS 默认 `LogLevel warn` 只记录警告和错误：含 4 字节字符、非法 UTF-8 或非法
控制字符时，`/var/log/cups/error_log` 会出现带原因的
`W [时间] [Job N] texttofp620kp: ... falling back to raster graphics`，
`lpstat -l -o` 的作业状态也会显示原因，随后走 `rastertofp620kp`。成功使用内置
字库的作业只由 filter 输出 INFO，不会出现在默认 `warn` 级别的 error_log 中；
需要查看成功日志或回退后的 INFO 时，把 `/etc/cups/cupsd.conf` 的 `LogLevel`
临时改为 `info` 或 `debug` 并重启 CUPS，然后重新打印；此时
`texttofp620kp: printed with built-in fonts` 出现才说明实际走了内置字库。
也可以查看作业控制文件里的提交格式（作业号 `N` 对应 `cNNNNN`）：

```bash
sudo strings /var/spool/cups/c00032 | grep -A1 document-format
# text/plain  -> 会交给 texttofp620kp
# application/pdf -> 只走图形光栅链，不会用内置字库
```

## 打印方向与质量

FP-620K+ 自身的“打印方向”设置默认为 `AUTO`。厂商 GPD 虽然定义了
`CmdUniDirectionOn/Off`（`ESC U 01/00`），但从未实际发送；旧版驱动也未发送
`ESC U`，于是打印机回落到双向打印。双向模式下，从左到右和从右到左的落点相差
约 1 mm，竖线和文字会在相邻打印带之间左右交错，看起来像“锯齿”或“重影”。

filter 在每页开始时发送 `ESC U 01`，PPD 暴露为：

| 选项 | 行为 | 相对速度 |
| --- | --- | --- |
| `PrintDirection=Unidirectional`（默认） | 每遍都从左到右，竖线笔直 | 100% |
| `PrintDirection=Bidirectional` | 左右交替，落点差约 1 mm | 约快 9% |

整页图形校准页实测：单向 76 秒，双向 70 秒。按“质量优先”原则默认单向。
如果打印机本体被厂商工具持久设为 `0=双向`，`ESC U 01` 可能被忽略；此时应把
本体设置改为 `1=单向` 或恢复为 `2=自动`。

字符模式的初始化序列同样包含 `ESC U n`（`PrintDirection` 为 `Unidirectional`
时 `n=1`，否则 `n=0`）。

队列默认值可用 `lpadmin` 持久化（重启 CUPS 后仍有效）：

```bash
lpadmin -p FP620K -o Resolution=360x180dpi -o PrintDirection=Unidirectional
lpadmin -p FP620K-Text -o PrintDirection=Unidirectional
lpoptions -p FP620K -l        # 带 * 的即当前默认值
lpoptions -p FP620K-Text -l
```

## 分辨率与实测

| 模式 | CUPS 光栅 | 打印遍数 | 校准页实测 | 评价 |
| --- | --- | --- | --- | --- |
| `360x180dpi`（默认） | 360×360，纵向游程折叠 | 1 | 约 109 秒 | 横笔画完整，文字清晰，竖线笔直，显著减轻 OR 加粗/粘连；1-bit 灰阶仍有限 |
| `180x180dpi` | 180×180 | 1 | 76 秒 | 最快；细横笔画可能丢失，适合草稿 |

### 为什么 360×180 要先按 360×360 光栅化

Ghostscript 直接把中文小字光栅化到 180 dpi 纵向时，会把只有 1 像素高的横笔画
丢掉，表现为“式、一、位、是、若、有、表、边、右、本”等字固定缺一横。同一文档
用 360×360 光栅化时横线是完整的，所以这不是断针或打印机故障。

现在 PPD 的 `360x180dpi` 选项会让 CUPS 先生成 360×360 光栅，filter 再按列把纵向
黑色游程折叠成 180 dpi：长度 L 的连续黑色游程输出 ceil(L/2) 行，对“奇数行起始、
偶数长度”的游程丢弃末端输出行，最后以 360×180 单遍输出。简单的“有黑即黑”（OR）
合并会让奇数行起始、偶数长度的笔画多占一行输出行（例如 1 像素细横线被打印成 2 行），
造成文字加粗和笔画粘连；游程折叠既保留细横笔画，又避免这种加粗。主机端需要多处理
一倍光栅数据，但打印时间主要由打印机决定，和原来的 360×180 基本相同。

360×180 是图形队列推荐的“清晰文字”档，并已设为 PPD 和队列默认值；需要更快时
选 180×180。PPD 只提供 `360x180dpi` 和 `180x180dpi` 两种输出模式，已移除两遍
交错的 360×360 输出模式。

## 几何校准

PPD 的可打印区从纸边 18 pt（左/右）和 36 pt（上/下）开始。打印头的机械原点与
可打印区并不重合，filter 用两个常量描述机械原点相对纸边的位置：

| 常量 | 默认值 | 含义 |
| --- | --- | --- |
| `DEFAULT_ORIGIN_X_PT` | 9.8 pt | 机械原点距纸张左边 |
| `DEFAULT_ORIGIN_Y_PT` | 11.6 pt | 机械原点距纸张上边 |

这两个值来自实机校准：标尺在 0 时，最初按 Ghostscript 参考值（24 pt）打印的中心
十字偏左 5 mm；把原点改为 9.8 pt 后整幅内容右移约 4.94 mm，同时不再裁掉最左侧
15 列光栅。360×180 模式下同样的原点换算为 41 个横向点、61 个纵向点。

需要现场微调时不必重新编译，可直接传作业选项（单位：pt，72 pt = 1 英寸）：

```bash
lp -d FP620K -o fp620k-origin-x=9.8 -o fp620k-origin-y=11.6 文件.pdf
```

- 增大 `origin-x`：图像左移；减小则右移。
- 增大 `origin-y`：图像上移；减小则下移。

打印机本身的手动纸张位置标尺应保持在 0，驱动会按机械原点补偿。若你更习惯用标尺
补偿，也可以把标尺调到合适位置后不再改动作业选项。

校准页原稿和预览：

- `tests/calibration.ps`：PostScript 原稿
- `tests/calibration-preview.pdf` / `.png`：与打印内容一致的预览，可用于对比完整性

校准页包含：可打印区边框、距左/上边各 1 英寸的标线、中心十字、10 mm 刻度、字符
样本和实心块。

## 状态回读

后端在打印前、打印中和打印后调用 `LPGETSTATUS`，把 1284 状态字节翻译成 CUPS
`STATE:` 消息：

| 位 | 名称 | 含义 | 驱动动作 |
| --- | --- | --- | --- |
| `0x20` | `LP_POUTPA` | 缺纸 | `+media-empty`，并等待装纸（默认 120 秒） |
| `0x10` | `LP_PSELECD` | 选中/在线 | 未选中时 `+offline` |
| `0x08` | `LP_PERRORP` | 无错误（低有效，usblp 已反转） | 出错时报告设备错误 |
| `0x80` | `LP_PBUSY` | 忙 | 用于判断任务是否排空 |

健康空闲状态为 `0x18`（selected + no error，不忙）。缺纸等待时间默认 120 秒，
由 backend 启动时从 CUPS 服务环境读取 `FP620K_PAPER_WAIT`（秒，0 表示不等待）；
普通 `lp` 命令里的同名环境变量不会传给 backend，需要修改 CUPS 服务环境后重启。

手动查看状态（需要 root，因为要打开设备）：

```bash
sudo /usr/lib/cups/backend/fp620kp --status
sudo /usr/lib/cups/backend/fp620kp --monitor    # 每秒采样，Ctrl-C 结束
```

**注意**：FP-620K+ 的 1284 状态字节没有独立的“机盖打开”或“色带耗尽”位，厂商
Windows 驱动也没有机盖检测选项，因此本驱动不做这两类猜测。缺纸时打印机自身会
亮灯并暂停，装入纸张后继续；backend 同时按 `LP_POUTPA` 报告 `media-empty`，并
在检测到缺纸时等待装纸。

## 已知限制

- 整页都有内容的校准页实测：180×180 单向 76 秒、360×180 单向约 109 秒
  （主机按 360×360 光栅化）；普通文档通常快得多。
- 180×180、360×180 均已实机验证；120×180、90×180 已在代码中实现，
  但未逐一实机验证。180×180 纵向只有 180 dpi，细横笔画仍可能丢失，正式文稿
  建议用默认的 360×180。
- 360×180 仍是 1-bit 光栅：游程折叠只减轻 OR 合并造成的加粗，无法恢复 Ghostscript
  二值化时丢失的灰阶。照片、渐变和半色调页仍可能比 180 dpi 理想参考偏深或出现颗粒。
- 内置字库字符模式只适用于 ASCII 可打印字符、CR/LF/TAB/FF 和 GB18030 编码为
  1/2 字节的字符；4 字节 GB18030 字符（CJK 扩展区、emoji、半角片假名等）、
  非法 UTF-8 和非法控制字符会自动回退图形模式并变慢，且作业日志会有 WARNING。
- 内置字库模式不应用 PPD 的纸型、边距、分辨率和字体大小，只按字符流、固定
  制表位和换页输出；需要精确版面时请使用 `FP620K` 图形队列或打印 PDF。
- 输入必须是 UTF-8；旧式 GBK/GB18030 文本请先转换为 UTF-8，否则会被判为
  非法 UTF-8 并回退图形（由 `texttopdf` 处理，也可能因源文件不是有效 UTF-8
  而失败）。
- CUPS 2.4 会提示“打印机驱动已弃用”，这是 CUPS 3.x 的整体方向，不影响当前
  使用。未来可把同一套 ESC/P2K 逻辑移植到 PAPPL Printer Application。
- 图形路径依赖主机端字体和 Ghostscript 光栅化；内置字库路径不依赖主机字体，
  但仅限上述安全字符集。
- 厂商 Windows 驱动本身没有机盖检测选项，本驱动也不做没有依据的机盖/色带映射。

## 故障排查

```bash
lpstat -p FP620K -l                 # 队列和当前状态
lpstat -p FP620K-Text -l
ls -l /dev/usb/lp0                  # 设备是否存在
ls -l /usr/lib/cups/backend/fp620kp # 必须是 -rwx------ root root
sudo /usr/lib/cups/backend/fp620kp --status
```

- `cannot open /dev/usb/lp0`：后端权限不对，或 `usblp` 未绑定。重新执行
  `./install.sh` 并确认 backend 权限为 `0700`。
- 没有 `FP620K-Text` 队列：Debian 包不会自动改队列配置，重新运行
  `sudo fp620kp-setup`（或源码安装的 `./install.sh`）同时创建/更新两个队列。
- 文本作业很慢或日志出现 `falling back to raster graphics`：文本中含 4 字节
  GB18030 字符（如 emoji、CJK 扩展区汉字、半角片假名）、非法 UTF-8 或非法
  控制字符。用 `fp620kp-text --check 文件` 查看具体字符、行列和字节位置；
  这是预期回退，不是驱动故障。若输入是 GBK 而非 UTF-8，请先转码。
- 文本队列输出没有按纸型/分辨率排版：`FP620K-Text` 的安全纯文本使用内置字库
  固定字符模式，不执行图形排版；需要版面控制时用 `FP620K` 或打印 PDF。
- FeatherPad 等 GUI 编辑器打印文本没有走内置字库：它们的打印对话框提交的是
  `application/pdf` 而不是 `text/plain`，即使目标是 `FP620K-Text` 也走图形光栅链；
  请用 `lp -d FP620K-Text 文件.txt` 提交纯文本。
- 任务一直“正在打印”：针式打印机本身很慢；用 `ps aux | grep fp620kp` 确认后端
  仍在写数据。
- 打印位置偏移：先用 `fp620k-origin-x/y` 作业选项微调，确认后再改源码默认值。
- 竖线左右交错、文字有重影：确认作业使用 `PrintDirection=Unidirectional`；若仍无效，
  检查打印机本体的 `Prt_Direction` 是否被厂商工具设为 `0=双向`，改为 `1=单向` 或
  `2=自动`。
- 中文小字固定缺横笔画：0.1.0 的 360×180 直接按 180 dpi 光栅化会丢细横线；
  0.1.1 起默认 360×180 使用 360×360 光栅并合并行；0.1.3 起改为纵向游程折叠，
  在保留细横笔画的同时减轻文字加粗/粘连。
