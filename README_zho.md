<!-- =============================================================================
SYNWAVE-ENCODER
Copyright (C) JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
GPL-3.0-or-later - see LICENSE
============================================================================= -->

<p align="center">
  <img src="images/SYNWAVE_BANNER.svg" alt="SYNWAVE-ENCODER banner" width="100%">
</p>

# SYNWAVE-ENCODER

<p align="center">
  <a href="README.md">English</a> |
  <a href="README_spa.md">Español</a> |
  <a href="README_deu.md">Deutsch</a> |
  <a href="README_fra.md">Français</a> |
  <a href="README_ita.md">Italiano</a> |
  <a href="README_jpn.md">日本語</a> |
  <b>简体中文</b> |
  <a href="README_por.md">Português</a>
</p>

**SYNWAVE 项目自主开发的编码引擎。**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**真实状态:** 本仓库处于初期阶段。仅实现了下列内容，也未在任何 SYNWAVE 实体硬件上运行过。

---

## 📋 概览

| | |
|---|---|
| 版本 | `0.0.9` |
| 成熟度 | 可用 |
| 技术栈 | C++20 |
| 目标环境 | 计算模块上的 Linux |
| 许可证 | GPL-3.0-or-later |
| 测试 | 39 (`ctest`) |

## 📡 项目简介

SYNWAVE 项目自主开发的编码引擎。

SYNWAVE 是一个数字 FM（87-108 MHz）与 DAB（174-230 MHz）发射机/激励器项目，提供用于外部功放的低电平射频输出。以上为设计目标，并非实测数据。

## 🧩 架构

<p align="center">
  <img src="images/architecture.svg" alt="架构" width="100%">
</p>

它从 SYNWAVE-MEDIA 取得采样，并把帧交给 SYNWAVE-MUX。DAB+ 音频可由自研的 AAC LC 编码器或外部编码器编码，复用流也可以以已编码的形式（ETI 或 EDI）到达。用于 FM 的多段音频处理器已以库的形式编写完成，仅在计算机上运行过。

### 第一个实验室阶段的范围

仅 FM、单载波、无功率放大器。工作同时从 FM 路径（为复合信号准备的立体声音频）和 DAB+ 数据模型开始。FM 复合信号和 RDS 数据由 SYNWAVE-MUX 生成；本仓库只负责音频编码以及业务信令的准备。

### 可插拔的编解码器接口

`include/synwave/codec.hpp` 定义了如何接入音频编解码器。SYNWAVE 不链接也不分发任何第三方编解码器：本仓库的 AAC LC 与 HE-AAC 编码器为自行编写（专利说明见 `docs/CODEC_STAGES.md`）。用户也可以通过该接口接入自选并另行提供的编解码器。

- `CodecConfig`：PCM 采样率、声道数（1 或 2）、目标比特率（8 至 384 kbps）以及一帧中每声道的采样数（DAB+ 帧长为 960）。`validate()` 检查范围。
- `PcmFrame`：一帧介于 -1 与 +1 之间的交错浮点数，数量恰好为 `frame_samples * channels`。
- `AccessUnit`：编解码器为一帧生成的字节。
- `Codec`（抽象）：`name()`、`test_only()`、`state()`、`configure()`、`encode()`、`flush()`、`reset()`。可能失败的方法成功时返回空字符串，否则返回问题描述。状态为 `Unconfigured`、`Ready` 或 `Failed`；编码失败会使编解码器停留在 `Failed` 且不追加任何内容，只有 `reset()` 能恢复。
- `NullTestCodec`（`null-test`）：不压缩。每个访问单元就是 16 位小端 PCM 的帧。它仅用于主机测试，会报告 `test_only()`，除非开启 `allow_test_codecs`，否则目录会拒绝它。切勿用它发射。
- `CodecCatalog`：按名称，从其中注册的工厂创建已配置的编解码器。名称 `none`（默认）不创建任何东西。
- `parse_codec_selection()`：从配置文本读取编解码器名称、`allow_test_codecs` 和 `CodecConfig` 的值，见 `docs/examples/codec.conf`。所有值都在文件中，代码里没有。

插件实现 `Codec`，在目录中注册一个工厂，并通过 `codec = <名称>` 选择。本仓库的 AAC 编码器也以这种插件形式提供，已在 PC 上测试；以上内容尚未在 SYNWAVE 硬件上运行过。

### FM 多段音频处理器

`include/synwave/fm_processor.hpp` 将 48 kHz 的干净立体声音频处理为带预加重的 192 kHz 音频，可直接送入 SYNWAVE-MUX 的立体声发生器：低切、相位旋转器、带静音门限的慢速电平控制、五个带压缩器和前视限幅器的频段、预加重、带过冲校正的削波器，以及不让任何采样超过设定上限的末级限幅器。延迟固定（默认设置下 4.5 ms）。DAB+ 不经过它。它只在计算机上运行过，设备上尚无任何程序调用它，也没有人通过试听评价过它的音色；见 `docs/PROCESSOR.md`。每个频段还可以有独立的慢速电平控制（默认关闭），各频段的压缩器和限制器也可以关闭。

### DAB+ 音频超帧

`include/synwave/dabplus_superframe.hpp` 将 120 ms 音频的访问单元封装为 ETSI TS 102 563 的超帧：帧头（音频参数、访问单元位置和 Fire 码）、带 CRC 的各访问单元，以及采用虚拟交织的 Reed-Solomon RS(120, 110) 校验字节（子信道每 8 kbit/s 对应 120 字节）。访问单元总长必须等于 `au_payload_bytes()`，因此编解码器插件需要据此确定大小。`read_super_frame` 负责检查和解包，不做纠错。构建器按原样接收访问单元，因此节目相关数据必须事先放在其中。使用本仓库的 AAC 编码器时，CI 中的软件接收机 dablin 已能解码；尚未用无线电接收机试过。

### 节目相关数据：动态标签与 DL Plus

`include/synwave/dab_pad.hpp` 随音频发送文字：ETSI EN 300 401（7.4 条）的动态标签以及 ETSI TS 102 980 的 DL Plus 标记命令。

- `Inserter::set_message` 接收最长 128 字节的标签（UTF-8，或每字符一字节的 EBU Latin 字符集）以及最多四个 DL Plus 标记；`next_pad_field` 返回下一个音频帧或访问单元的 X-PAD 和 F-PAD 字节，并重复发送标签直到它改变。`clear_display` 要求接收机清除显示。
- 标签按 16 字节分段发送，每段带 CRC，整个标签发完后才发送其 DL Plus 命令；切换位和链接位随变化更新。支持短 X-PAD 和可变长度 X-PAD，每个字段一个数据子字段。
- `data_stream_element` 将 PAD 字段封装为 DAB+ 访问单元的第一个元素（ETSI TS 102 563 的 5.4 条）。编解码器插件需要为它留出空间，一个访问单元的 PAD 属于下一个访问单元的音频。
- 设置和标签来自文本，见 `docs/examples/pad.conf`。

尚未实现：每个字段多于一个数据子字段，以及在 FIC 中通告该应用（这属于复用器）。该文字已在 CI 中由 SYNWAVE-TOOLS 的软件接收机读回，尚未用无线电接收机试过。

### 音频输入、EDI 与节目数据

`include/synwave/stream_input.hpp` 为服务提供音频：循环播放的文件、TCP 上的原始 PCM、L16 或 L24 的 RTP、由 SDP 文件描述的 AES67、经 ALSA 的声卡（含 USB）、Icecast 风格的 HTTP 流，或用户自己的程序。自带时钟的信号源会重采样到服务的时钟，并报告 VU 表（峰值、RMS、峰值保持、削波）与静音；不包含任何压缩音频解码器。通过 TCP 或 UDP 的 EDI 向复用器供数，可选 PFT 与 Reed-Solomon。动态标签可在曲名与电台消息之间轮换，幻灯片来自受监视的文件夹。详见 `docs/RUNNING.md`。 还可接入 GStreamer 管道（`gst:`）、VLC 能播放的任何内容（`vlc:`）以及 JACK 客户端（`jack:`），均通过这些项目自己的程序实现；本项目不包含也不链接它们。

### 声道模式：支持矩阵

| 模式 | AAC LC / HE-AAC（DAB+） | HE-AAC v2（DAB+） | Layer II（DAB） |
|---|---|---|---|
| `mono` | 支持 | 不支持 | 支持 |
| `stereo` | 支持 | 不支持 | 支持 |
| `joint_stereo` | 支持 | 不支持 | 支持 |
| `dual_mono` | 不支持 | 不支持 | 支持 |
| `parametric_stereo` | 不支持 | 支持 | 不支持 |

用 `channel_mode` 选择模式（默认 `auto`）；无法编码的组合会被拒绝并说明原因。DAB+ 支持每秒 48000 或 32000 个采样，Layer II 支持 48000 或 24000。3 至 8 声道的输入可缩混为立体声（默认关闭）。未实现 MPEG Surround。`docs/SUPPORT_MATRIX.md` 列出全部比特率，每一项都用他方解码器解码验证。

## 🔧 当前内容

- 音频输入：交错的 PCM（16 位、24 位、32 位浮点；1 至 8 声道）转换为浮点数，允许的采样率来自配置文本。
- FM 路径：50 us（默认）或 75 us 预加重，或不加重，工作在 96 kHz 及以上；其他采样率的音频需先重采样。
- DAB+：由复用集、业务、组件和动态标签文本构成的数据模型，带校验和文本读取器；可将已编码的访问单元封装为音频超帧，并以节目相关数据发送带 DL Plus 标记的动态标签。音频编码支持 AAC LC、HE-AAC 和 HE-AAC v2，以及用于传统 DAB 的 MPEG Layer II。
- 一个用于 FM 的多段音频处理器（输入 48 kHz，输出 192 kHz），以库的形式提供，用合成信号试过。
- 自研的 AAC LC 编码器为 DAB+ 编码音频（服务中使用 `source = aac`，48 kHz）。AAC LC 适用于立体声约 96 kbit/s 及以上，HE-AAC（SBR，默认关闭，48 kbit/s 及以下总是使用）适用于约 32 至 80 kbit/s，HE-AAC v2（参数立体声，默认关闭）适用于约 24 至 48 kbit/s；仅用软件解码器验证过，未经试听或接收机验证。AAC 可能需要专利许可（`docs/CODEC_STAGES.md`）。
- 一个服务程序运行两条通路：DAB+ 超帧（静音或来自用户选择的外部编码器），带动态标签和幻灯片，输出到文件或经 TCP 发送 EDI。
- `synwave-dabframes` 把访问单元文件当作不透明字节打包成供 SYNWAVE-MUX 使用的 DAB+ 超帧并进行检查；另有传统 DAB 音频（MPEG Layer II）的帧层。两者都不编码音频。它还可以把动态标签和 MOT 幻灯片放入这些超帧（尚未用接收机验证）。

所有设置都来自配置文本，见 `docs/examples/`。一切都在主机上用合成数据运行；尚未在 SYNWAVE 硬件上运行过任何内容。
- 实时输入（ALSA 与 USB 声卡、AES67、RTP）带时钟漂移补偿、电平与静音检测；通过 TCP 和 UDP 输出 EDI；已在 CI 中经回环地址用其他程序验证，未用真实设备验证。
- AAC LC 和 HE-AAC 默认使用第二个心理声学模型（`psy_model = improved`；`classic` 保留第一个）。它比第一个更接近原声，但仍不及参考编码器。

## 📊 项目状态

| 项目 | 状态 |
|---|---|
| 结构、测试与 CI | 🟡 |
| 功能 | 🟡 |
| 实体硬件验证 | 🔴 |

🟡 已开始，💡 计划中，🔴 未进行。

## 📂 仓库结构

```text
SYNWAVE-ENCODER/
├── .github/
│       # 工作流与模板
├── docs/
│       # 文档与插图来源
├── images/
│       # 横幅、图标和插图
├── include/
│       # 公共头文件
├── tests/
│       # 测试
├── tools/
│       # 仓库工具与校验器
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # 本文档的八种语言版本
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # 贡献、行为准则、安全与支持
├── .gitattributes, .gitignore
│       # Git 设置
├── CMakeLists.txt
│       # 构建配置
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # 构建、测试和运行脚本
├── CHANGELOG.md
│       # 变更记录
├── LICENSE
│       # 许可证全文
└── synwave.project.json
        # 项目清单
```

<p align="center">
  <img src="images/repository-structure.svg" alt="仓库结构" width="100%">
</p>

## 🚀 快速开始

先校验仓库，再构建和测试。构建也会在 GitHub Actions 中运行。

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ 安全

默认不发射任何信号。解除保险与配置相互独立，独立的硬件射频禁止具有最终决定权；过期或缺失的数据视为未知，绝不视为正常。在大多数国家，发射需要许可证。

## 🔗 相关仓库

**SYNWAVE** 由相互独立的仓库组成。每个仓库有自己的版本、测试和 README，完整列表如下：

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - SYNWAVE 的共享模型：其他仓库所依赖的契约和定义。
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - SYNWAVE 的公开文档，以及绘制品牌图形并生成所有仓库 README 的工具。
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - SYNWAVE 的服务器：客户端获取 API、状态和编排功能的唯一入口。
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - 用于在电脑上配置和操作 SYNWAVE 的 Web 应用。
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - 设备的本地控制台，运行在 ESP32-P4 触摸屏上。
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - 用于工作台或墙面的独立面板：10.1 英寸 ESP32-P4 触摸屏，可单独运行，通过以太网或 Wi-Fi 连接服务器。
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - 用手机或平板监控和控制 SYNWAVE 的 Android 应用。
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - 用于监控和控制 SYNWAVE 的 iPhone 应用，移植自 Android 版。
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - 在手腕上查看警报和简要状态的 Wear OS 应用。
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - 媒体接入：编码之前的信号源、缓冲、重采样和元数据。
* **SYNWAVE-ENCODER** (本仓库) - SYNWAVE 项目自主开发的编码引擎。
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - 按广播标准进行复用，面向 FM 和 DAB。
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - 播出业务的排期与协调：配置档、连续性和故障切换。
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - 服务与硬件之间的边界：抽象层、驱动和监督。
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - FPGA 设计：信号通路的实时部分及其硬件保护。
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - 射频控制：配置档、发射许可、校准数据和遥测。
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - 对从输出信号耦合出的采样进行采集和测量。
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - 载板设计文件：转换器、时钟、低电平射频和联锁。
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - FM 与 DAB 独立功放级及其滤波和散热的设计。
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - 电源、直流配电、保护和上电时序的设计。
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - 模块内控制器的固件：功放模块、电源和辅助监督器。
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - 计算模块的 Linux 镜像，包含服务、更新和恢复功能。
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - 交付：打包、签名、组件清单、部署和回滚。
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - 开发工具：校验器、诊断、日志分析和实验室辅助工具。
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - 面向整个生态系统的模拟器、一致性向量和测试台。
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - 供调用 SYNWAVE 公共 API 的程序使用的客户端库。
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - 在计算机上逐个查找、安装和更新 SYNWAVE 仓库，可使用命令行或支持八种语言的窗口。

## 👤 作者

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 许可证

参见 [LICENSE](LICENSE) (GPL-3.0-or-later).
