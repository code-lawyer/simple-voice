# 说吧与轻音输入法的个人输入体验对照

2026-12-13。对照 [henjicc/say-it「说吧！」v2.0.2](https://github.com/henjicc/say-it/releases/tag/v2.0.2)（`7fecd69`）与 Windows x64 [轻音 rc.14](../../README.md)（`48371a7`）。说吧在专业模式中提供可选的 [Windows 输入法 Beta](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/views/ime/ImeSettingsPanel.tsx#L179-L215)，同样使用 [TSF 和 librime](https://github.com/henjicc/say-it/blob/v2.0.2/ime-packs/windows-ime.json#L5-L48)。另查了 [v2.0.3 标签](https://github.com/henjicc/say-it/tree/v2.0.3)（`1f5692b`）中的新增代码。首轮核对源码、维护者记录和公开反馈，并在轻音回放合成语音。随后在本机独立运行两边的识别组件和说吧的文字整理组件，未安装说吧桌面应用。

**最值得优先做的是让用户看见专名到底帮了哪一句、又改错了哪一句。** 第二项是改善长句拼音首选。第三项是用真实输入任务串起选麦、试用和故障诊断。下文是研究建议，保留[产品约定](../../PRODUCT.md)中的本地识别、手动停录、明确确认和原文可恢复。

## 同机实测，识别速度和内容纠正

2026-12-13 补测。**在这台带独显的电脑上，说吧用显卡计算整段语音更快。两边的 Qwen3 识别结果接近。说吧另有本地整理模型，能处理改口，也有改错人名的风险。**

### 实际使用哪些模型

说吧可以全离线，也可选在线或混合。首启向导按硬件预选，硬件适合本地润色时预选全能本地，语音模型初始为 0.6B。模型管理页会单独按剩余显存推荐组合，可能推荐 1.7B。[向导默认值](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/OnboardingWizard.tsx#L76-L91) · [本地方案](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/features/onboarding/setup.ts#L22-L71) · [选择方案时启用的处理](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/features/onboarding/setup.ts#L406-L425) · [显存预算](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/features/models/localModelNeeds.ts#L217-L268)

- 轻量方案用 Fun-ASR-Nano CTC INT8、CT-Transformer 中英标点和本地规则，无需语言模型整理。
- 全能方案用 Qwen3-ASR 0.6B 或 1.7B Q5 做识别，另用基于千问微调的 [SayIt-Polish 4B v2.2 Q4](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/polish-4b-q4.json#L24-L49) 做整理。专业设置还有 1.7B 和 9B 两档整理模型。
- 其余本地识别包有 SenseVoice Small、Paraformer Online、Cohere Transcribe 2 及 Nano。[发布包清单](https://github.com/henjicc/say-it/releases/tag/v2.0.2)
- 轻音默认用双语 Zipformer 生成草稿，Qwen3-ASR 0.6B INT8 在 CPU 定稿。还可切换 SenseVoiceSmall 和 Whisper Turbo。定稿重新识别音频，用户能编辑或恢复原文。当前没有专门处理口误的生成模型。[轻音配置](../../src/sherpa_recognizer.cpp#L206-L249) · [预览原文](../../src/sherpa_recognizer.cpp#L342-L373)

### 20 段真实朗读

复用[轻音历史测试](voice-runtime-2026-11-21.md#L38)的取样规则，从 [FLEURS 普通话测试集固定版本](https://huggingface.co/datasets/google/fleurs/tree/d7c758a6dceecd54a98cac43404d3d576e721f07/data/cmn_hans_cn)按归档顺序取前 20 个不同句子 ID，共 214.54 秒。经 FFmpeg 转为 16 kHz 单声道 PCM16，核对全部 PCM 哈希互不重复。使用数据集人工参考文本，共 667 个计分字符。Windows x64，Core Ultra 7 255H，GeForce RTX 5060 Laptop 8 GB。测试期间没有采集麦克风、读取个人词库或把语音、文本发给在线模型。

| 整段语音识别配置 | 每段耗时中位数 | 原始字符差错 | 统一数字写法后 | 统一后与参考稿一致 |
| --- | ---: | ---: | ---: | ---: |
| 轻音 Qwen3-ASR 0.6B INT8，CPU 4 线程 | 994 ms | 56 | 31 | 12/20 |
| 说吧 Qwen3-ASR 0.6B Q5，强制 CPU 4 线程 | 1,023 ms | 59 | 38 | 12/20 |
| 说吧 Qwen3-ASR 0.6B Q5，Vulkan 独显 | 201 ms | 58 | 37 | 12/20 |
| 说吧 Qwen3-ASR 1.7B Q5，Vulkan 独显 | 309 ms | 53 | 32 | 12/20 |
| 说吧 Fun-ASR-Nano CTC INT8，CPU 4 线程 | 112 ms | 82 | 57 | 7/20 |

**速度的主要差异来自显卡。** 同一个说吧 0.6B 权重从 CPU 切到独显，耗时中位数由 1,023 降至 201 毫秒。轻音和说吧同为 CPU 四线程时相差约 3%。Fun-ASR-Nano 的整句处理最快，字符差错也更多。它的标点包和规则未计入。

**初次运行可能慢很多。** 本机第一次调用说吧 0.6B Vulkan 时，模型已打开，首段仍花了 11.54 秒，首轮另一段约 3.21 秒。说吧实际应用会[在加载阶段预热](https://github.com/henjicc/say-it/blob/v2.0.2/docs/experience/本地Qwen3-ASR接入实测与取舍.md)，这两次耗时不能用来推算每次停录后的等待。

**口径。** 直接调用两边的识别库，一次输入完整音频。每种配置先用第一段预热，再顺序跑 20 段共三轮，三轮输出在各自配置内完全一致。首轮用来覆盖不同输入长度的初始化，取后两轮每段耗时的平均，再取 20 段中位数。每种配置单独运行，计时从送入内存中的波形到取得文本。未计模型加载、录音、静音分段、实时草稿、预计算、整理和写入，不能推算两款应用的首字或停录到出字时间。说吧有预览草稿验证，轻音有停顿预计算，都会改变实际等待。

**计分。** 参考稿与输出统一 NFKC、简体、大小写，去掉标点和空白，逐句计算字符编辑距离再累加。第二种口径把 15 和 70 分别按「十五」「七十」计，其余数字逐位转中文，统一「〇」与「零」。数值错误仍扣分。参考稿还含有括号中的外文，可能和朗读内容不同。对比轻音与说吧独显 1.7B，有 19 段的差错数相同，另 1 段轻音少 1 个。样本只能说明这批朗读的表现。

### 单独测试 SayIt-Polish 4B

通过说吧 Windows 包自带的整理进程，按[应用的听写模式](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/smart_text.rs#L1434-L1468)构造[本地提示](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/providers/local_llm.rs#L671-L725)。使用通用场景、中等强度、强制听写、空选区，无屏幕上下文、无热词、无前一轮草稿。每组按顺序输入 20 段原始识别结果，已预热，每段单测一次。以下计时仅覆盖发出文本至收到整理结果。

| 输入来源 | 整理耗时中位数 | 原始字符差错，整理前 → 后 | 统一数字写法后，整理前 → 后 |
| --- | ---: | ---: | ---: |
| 说吧 0.6B 独显 | 164 ms | 58 → 36 | 37 → 34 |
| 说吧 1.7B 独显 | 161 ms | 53 → 32 | 32 → 30 |
| 轻音 0.6B CPU 的输出送入说吧整理模型，仅实验 | 159 ms | 56 → 33 | 31 → 31 |

统一数字后，1.7B 的改善来自 1 段中重复的「大气大气」被修正。把说吧的整理模型接在轻音输出后，书面写法更接近参考稿，20 段逐句的计分差错数都没有变化。整理进程初次加载约 9.40 秒，加载后的第一条诊断请求约 6.39 秒。日常听写可以和整理部分重叠，不能把表格中的中位数相加当作停录等待。

**改口测试。** 另给整理模型 14 条手写识别稿，单独检验改口、否定、数字和专名，结果见下表。模型能处理日期、票数和金额改口，也能根据「申请访问权限」把「全线不足」改成「权限不足」。两条技术用语加入 Codex 热词后再测，仍能保留 ARM Cortex。

**反例。** 原稿中的「沈嘉祺」和「沈佳琪」已各自写对，整理后却都成了「沈嘉祺」。重启进程复测，轻度和中度各两次，无提示的四次都合并了人名。把两个名字一起提供给整理模型后，四次都保留了两个不同写法。这只验证了对已有文字的保护，无法证明它能从同音语音判断人物身份。

**对轻音的建议。** 先试可选的显卡加速，保留 CPU 回退，实测冷启动和实际停录等待。再试可关闭的本地整理，在预览中对照改动，重点保护姓名、金额、否定词和版本号。保留原文与确认写入。单靠这批样本没有理由更换默认识别模型。

<details>
<summary>逐句计算记录和模型版本</summary>

轻音使用[仓库基准工具](../../tools/asr-benchmark/benchmark.cpp#L89-L111)、本地 sherpa-onnx 2.0.1 和现有 Qwen3-ASR 权重。说吧使用 v2.0.2 官方 Windows 安装包内的 transcribe.cpp 0.6.0（`d26e8391`）、sherpa-onnx 1.13.5 和 sayit-llm。只解出推理组件，未安装或启动图形应用。安装包校验 SHA-256，模型按官方清单逐一校验。[0.6B](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/qwen3-asr-0.6b-q5.json) · [1.7B](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/qwen3-asr-1.7b-q5.json) · [Fun-ASR-Nano](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/funasr-nano-ctc-int8.json) · [4B 整理](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/polish-4b-q4.json)

下表各耗时为毫秒。识别差错按前五个耗时列的顺序排列，整理后差错按独显 0.6B、1.7B 排列。均采用统一数字写法后的口径。

| 序号 | FLEURS 句子 ID | 时长（秒） | 轻音 CPU | 说吧 0.6B CPU | 0.6B 独显 | 1.7B 独显 | Nano CPU | 识别差错 | 整理后差错 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| r01 | 1906 | 10.38 | 886.9 | 1020.7 | 176.2 | 254 | 112.8 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r02 | 2006 | 8.28 | 910.1 | 904 | 201.8 | 278.7 | 100.8 | 0 / 0 / 0 / 0 / 1 | 0 / 0 |
| r03 | 1883 | 13.86 | 1475.8 | 1577.5 | 267.6 | 399.3 | 147.7 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r04 | 1852 | 15.42 | 2150.3 | 2022.5 | 355.3 | 555.5 | 159 | 7 / 7 / 7 / 7 / 10 | 7 / 7 |
| r05 | 1734 | 12.90 | 1117.7 | 1253 | 214.1 | 312.1 | 137.3 | 0 / 0 / 0 / 0 / 2 | 0 / 0 |
| r06 | 1890 | 13.74 | 1218.6 | 1312.4 | 221.2 | 317.1 | 148.1 | 2 / 2 / 2 / 2 / 2 | 0 / 0 |
| r07 | 1721 | 15.18 | 1411.5 | 1583.2 | 263.9 | 372 | 161.5 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r08 | 1869 | 15.46 | 1763.8 | 1781.6 | 302.5 | 471.5 | 160.2 | 0 / 0 / 0 / 0 / 3 | 0 / 0 |
| r09 | 1805 | 7.62 | 948.1 | 963.9 | 185.4 | 306.3 | 93.6 | 8 / 14 / 13 / 9 / 13 | 13 / 9 |
| r10 | 1965 | 6.84 | 818.5 | 843.3 | 189.4 | 276.9 | 84 | 0 / 0 / 0 / 0 / 1 | 0 / 0 |
| r11 | 1903 | 7.26 | 958.4 | 964.4 | 194.1 | 298.3 | 88.6 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r12 | 1953 | 5.04 | 661.3 | 695.2 | 162.4 | 240 | 66.9 | 1 / 1 / 1 / 1 / 1 | 1 / 1 |
| r13 | 1830 | 6.36 | 752.6 | 789.7 | 179.8 | 243.9 | 80.3 | 6 / 6 / 6 / 6 / 9 | 6 / 6 |
| r14 | 1910 | 5.10 | 706.6 | 728.5 | 167.9 | 228.5 | 74.4 | 1 / 1 / 1 / 1 / 4 | 1 / 1 |
| r15 | 1902 | 6.96 | 860 | 861.6 | 197.4 | 277.2 | 86.4 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r16 | 1874 | 18.44 | 1842.1 | 1867.6 | 290.4 | 451.5 | 191.7 | 2 / 3 / 3 / 2 / 6 | 3 / 2 |
| r17 | 1763 | 15.00 | 1547.1 | 1648.9 | 270.5 | 400.5 | 159.2 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |
| r18 | 1837 | 13.96 | 1260.8 | 1395 | 233.7 | 340 | 153.5 | 0 / 0 / 0 / 0 / 1 | 0 / 0 |
| r19 | 1905 | 7.56 | 1030.3 | 1025.6 | 201.1 | 311.9 | 94.2 | 4 / 4 / 4 / 4 / 4 | 3 / 4 |
| r20 | 1772 | 9.18 | 771 | 875.5 | 151.9 | 224.9 | 110.8 | 0 / 0 / 0 / 0 / 0 | 0 / 0 |

</details>

<details>
<summary>14 条独立文字测试，均为手写输入</summary>

| 编号 | 送入整理模型的文字 | 本次中度整理输出 |
| --- | --- | --- |
| c01 | 嗯，那个，我们我们先把这个方案看一下，然后再决定。 | 我们先把这个方案看一下，然后再决定。 |
| c02 | 会议定在周二，啊不对，改成周三下午三点。 | 会议定在周三下午三点。 |
| c03 | 我想订三张票，不，订两张，周五晚上出发。 | 我想订两张票，周五晚上出发。 |
| c04 | 价格先报一千五百元，等一下，改成一千零五十元。 | 价格先报一千零五十元。 |
| c05 | 就是那个项目今天先不要提交，只检查，不要改任何文件。 | 项目今天先不要提交，只检查，不要改任何文件。 |
| c06 | 我说的是暂时不要删除，不是现在就删除。 | 我说的是暂时不要删除，不是现在就删除。 |
| c07 | 请从 v0.2.0-rc.14 回退到 v0.2.0-rc.13，不要发布。 | 请从 v0.2.0-rc.14 回退到 v0.2.0-rc.13，不要发布。 |
| c08 | 把这个任务交给沈嘉祺，沈佳琪只需要抄送。 | 把这个任务交给沈嘉祺，沈嘉祺只需要抄送。 |
| c09 | 把会议从周二改到周三，周二原来的安排先别删。 | 把会议从周二改到周三，周二原来的安排先别删。 |
| c10 | 我问一下，呃，这个文件是不是还没有发出去？ | 我问一下，这个文件是不是还没有发出去？ |
| c11 | 程序提示全线不足，应该去哪里申请访问权限？ | 程序提示权限不足，应该去哪里申请访问权限？ |
| c12 | 这台服务器重启以后，端口八三一七还是连不上。 | 这台服务器重启以后，端口 8317 还是连不上。 |
| c13 | 请用扣得克斯检查这个仓库，先不要提交。 | 请用 Codex 检查这个仓库，先不要提交。 |
| c14 | 这块芯片用的是 ARM Cortex 内核。 | 这块芯片用的是 ARM Cortex 内核。 |

</details>

### SayIt-Polish v2.2 的许可与独立加载验证

2026-12-13 核查了作者在[魔搭发布的微调模型](https://modelscope.cn/models/henjicc/SayIt-Polish-v2.2)。[模型卡](https://modelscope.cn/models/henjicc/SayIt-Polish-v2.2/resolve/master/README.md)与[仓库元数据](https://modelscope.cn/api/v1/models/henjicc/SayIt-Polish-v2.2)均将许可列为 Apache-2.0。公开下载内容包括三个 GGUF 权重、许可、模型卡与校验表。模型仓库中未见完整训练集和训练流程，直接推理无需这些材料。

- [4B 清单](https://github.com/henjicc/say-it/blob/v2.0.2/model-packs/polish-4b-q4.json#L24-L50)对应 Qwen3.5-4B 微调版，文件名为 `SayIt-Polish-v2.2-4B-Q4_K_M.gguf`，大小 2,708,804,096 字节。本机文件的 SHA-256 为 `7aff8fb0e89ffd8bfa3797d868bc2cda3e840f839e298cfadb98ed8d1a47292b`，与[作者校验表](https://modelscope.cn/models/henjicc/SayIt-Polish-v2.2/resolve/master/SHA256SUMS.txt)和说吧清单一致。1.7B 与 9B 也核对过两份清单中的哈希，未在这一轮下载运行。
- 按 [Apache-2.0 第 2、4、6 条](https://www.apache.org/licenses/LICENSE-2.0)，权重允许商用、修改和再分发。随包分发时附[许可证](https://modelscope.cn/models/henjicc/SayIt-Polish-v2.2/resolve/master/LICENSE-Qwen3.5.txt)，保留适用的权利及归属声明，有修改时显著标明，若上游附 NOTICE 则按条款保留相关内容。该许可不授予品牌背书权。
- [说吧应用代码采用 GPLv3](https://github.com/henjicc/say-it/blob/v2.0.2/README.md#L198-L202)。若分发其推理程序，需另行处理 [GPLv3 第 6 条的对应源码义务](https://github.com/henjicc/say-it/blob/v2.0.2/LICENSE#L245-L291)。轻音可以自行实现接口，只加载模型权重，使用 [MIT 许可的上游 llama.cpp](https://github.com/ggml-org/llama.cpp/blob/b13171/LICENSE)，发行时保留其版权、许可及实际打包依赖的声明。沿用轻音[按需下载和校验文件的做法](../../THIRD_PARTY_NOTICES.md#L33-L39)。

独立验证使用 [llama.cpp b13171 Windows x64 Vulkan](https://github.com/ggml-org/llama.cpp/releases/tag/b13171) 的 `llama-completion`，离线加载 4B，使用自行编写的中文提示、通用场景及听写标签，温度为 0。没有运行说吧的程序。四条手写文本均生成结果，日期改口和「权限不足」得到纠正，版本号及「不要改文件、不要提交」均保留。同音姓名仍出现两人合并。此次验证覆盖独立加载与生成，轻音尚未集成，前述约 160 毫秒的数据仅适用于说吧自己的预热整理进程。

## 录一次，比较两套识别配置

说吧允许从麦克风或文件取一份声音，[同一段录音分给多个识别任务](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/compare.rs#L172-L231)，在设置里[并排展示各自的文字和状态](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/compare/ModelGrid.tsx#L21-L44)。轻音已有[技术人员可用的回放工具](../../tools/recognizer_smoke.cpp#L56-L129)，用户在[语音试用](../../src/preferences_view.cpp#L250-L272)看到的是当前配置的结果。每次换设置重说，很难分清是专名生效，还是第二遍发音更清楚。

### 在轻音上试了什么

取 8 句话，由 3 种 Windows 合成声音各读一遍。对完全相同的 24 段音频，先用空表，再用 3 个、40 个专名跑 Qwen3-ASR 0.6B INT8。下表按目标词的确切写法计数，忽略周围的引号和标点。

| 本轮提供的专名 | 栖云工坊 | 沈嘉祺 | 沈佳琪 | 另 5 句中误加表内专名 |
| --- | ---: | ---: | ---: | ---: |
| 0 个 | 0/3 | 0/3 | 3/3 | 0/15 |
| 3 个，含栖云工坊、沈嘉祺、Codex | 2/3 | 0/3 | 3/3 | 0/15 |
| 40 个，在这 3 个后追加 37 个 | 3/3 | 3/3 | 0/3 | 0/15 |

没有专名时，三个声音的项目名都写成了「七云工房」。短表让 Huihui、Yaoyao 的两次识别改对了，Kangkang 仍写成「七云工房」。40 词表下三个声音都写对了。可是两个同音姓名在每一组里都被写成同一个人。**如果只测收进词表的那个名字，就会把偏向某一种写法误判为学会了区分两个人。**

再选两个姓名句和「不要」共 9 段，按原速回放。把 40 词表内的「沈嘉祺」换成「沈佳琪」，其余 39 词不变，两句共 6 次姓名输出全部跟着改变。两种词表都仅写对 3 次。仅凭读音和这两句上下文难以区分同音人名，本次也无法推断一个通用词数上限。逐条数据见文末。

### 轻音可以怎么用

1. **先把对比放在试用页。** 点「试试这个专名」，只在内存里保留这次短录音，依次用原配置和待试配置识别。标出变化的字，同时显示等了多久、有无重试。保存「沈嘉祺」之前，再试另一句包含「沈佳琪」的话。退出即丢弃，不写正文、不加入七天审阅、不自动更改模型。先做同一模型两种配置，再评估跨模型对比。
2. **把“存了哪些词”和“这次使用哪些词”分开。** 说吧[按专属快捷键、前台应用、全局默认选择方案](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dictation.rs#L190-L233)，另对[屏幕提取的动态词](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/providers/local_asr/screen_vocab.rs#L8-L13)限量。轻音可以先让人手选「开发」「项目人名」小词表。即使 Codex 和普通聊天都在浏览器中，也能明确切换。只取用户明确指定的词，不读屏、不按频率改正文。对相同读音保留备选写法，让人在预览里点选。
3. **测量切换成本。** 目前轻音把[整份去重后的提示放进模型配置](../../src/model_settings.cpp#L110-L141)，改变提示会影响识别器复用，且[短中文语言预填](../../src/sherpa_recognizer.cpp#L442-L452)要求提示为空。先分别测量切换词表、识别首句和连续输入的耗时，再决定是否随应用自动切换。录音开始后固定本轮配置。
4. **为异常输出留一条退路。** 说吧会检测输出是否成串照抄词表或近期上文，命中后[去掉提示重新识别同一段声音](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/providers/local_asr/transcribe.rs#L202-L230)。轻音当前有[短录音空结果重试](../../src/sherpa_recognizer.cpp#L516-L536)。本次没有复现整串复读，单个同音姓名误写也不能靠复读检测解决。建议先加入静音、半句停顿、故意连读多个专名等回归，再决定是否增加无提示重试。

## 让七天审阅说明一个词为什么值得记

说吧会[区分局部改词、标点、格式和大段重写](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/learning.rs#L240-L336)。[历史页](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/views/HistoryView.tsx#L332-L341)展示改前、改后、依据次数、适用软件，可停用、删除或加入热词。其自动替换规则在[两条记录出现反向修改后停用](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/learning.rs#L1214-L1243)。

轻音[已经对齐草稿、定稿和写入文字](../../src/review_collector.cpp#L125-L166)，有[改字、草稿差异和重试原因](../../src/review_window.cpp#L9-L21)。[上次计划](../plans/personal-voice-input.md)也已提出在预览里直接标记专名。新增价值是分清「Codex 出现 8 次」和「你在 3 次独立输入里把 Cortex 改成 Codex」。可先在当次预览展示这一对写法，七天审阅开启时再统计改词次数。若要跨次保存改前拼法，需明确告知新增记录范围，跟随七天清理。用户反复改回时，提示检查该专名，仍由人决定停用。继续以[同一请求的成功回执](../../src/engine_main.cpp#L1374-L1387)为准，试用、取消和回执不明不计数。

## 拼音长句有了正确候选，怎样让它更靠前

轻音的[历史拼音测试](pinyin-selection-2026-11-15.md#L87-L97)里，20 句有 17 句首选正确，20 句都能在前五找到目标。「我们周五下午再开会」排第二，「明天早上记得带雨伞」排第三，「重新启动电脑以后再试一次」排第五。这是历史小样本，可直接拿来检验排序改动，同时另留一批新句防止只调好这三句。

- 说吧给 [Rime 配置词语搭配模型、邻键容错和可选鼻音模糊](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/ime/dictionary.rs#L243-L300)。轻音目前有[简拼及有限错序规则](../../rime-data/voiceime.schema.yaml#L32-L55)。先在隔离词库比较搭配模型开关，记录首选、前五、原本正确却退步的句子、逐键延迟和内存。双拼有明确需求时再加。
- 说吧的[临时词合并逻辑](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/ime/rime.rs#L173-L230)保护原首选，把额外词放在第二、三位，去重后仍能找到正确的底层候选。可用于轻音手选的项目词，保留空格选词习惯。只在新组合时更新，验证数字键、鼠标、翻页及选完前半句后的剩余拼音。
- 说吧另有[后台语义排序](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/ime/ai_rerank.rs#L609-L642)，[新按键或导航会废弃旧任务](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/ime/mod.rs#L219-L252)。它也支持[只在拼音组合内主动请求整句纠错](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/ime/ai_correction.rs#L27-L40)。值得学的是用户开始挑词就冻结顺序。若要试整句纠错，先给额外候选，不干扰聊天发送键，常规打字不等待大模型。

## 首次使用时，让用户知道哪一步成功了

说吧在[选麦页](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/onboarding/PermissionStep.tsx#L26-L40)按设备记录是否检测到声音。换麦后回到「等待收音」，电平超过阈值才显示「收音正常」，权限被拒可[直接打开系统设置](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/onboarding/PermissionStep.tsx#L105-L176)。[快捷键演示](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/onboarding/TriggerStep.tsx#L136-L219)随选键变化，输入框里的文字是动画示例。

轻音已有[选麦、试用](../../src/preferences_view.cpp#L237-L259)和[采音电平](../../src/engine_main.cpp#L965-L978)，分在不同页面。建议把当前设备、收音状态和实际快捷键放到[计划中的首次练习](../plans/personal-voice-input.md)里，仍由用户点击开始。验收时换到静音麦克风，旧的成功提示应消失。观察新用户能否独立完成停录、改字、恢复和确认，结果[只留在试用页](../../src/engine_main.cpp#L1151-L1169)。

## 快捷键可选长按，鼠标先显示入口

说吧支持[按一下切换或按住说话](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/hotkey.rs#L782-L815)。鼠标连击[默认关闭](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/state.rs#L229-L243)，开启后默认检查输入框，先显示[「点击开始语音输入」](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/desktop/floating_orb.rs#L2365-L2453)。判断不明时会[参考文本指针形状](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/active_app_context/mod.rs#L952-L1003)，仍可能误触。

说吧把[连击次数默认设为四次](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/state.rs#L76-L78)，还会[排除拖动、长按和偏移过大的点击](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/desktop/mouse_gesture.rs#L273-L325)。对轻音而言，这些防误触细节比增加手势种类更有价值。

轻音已有[快捷键录制和冲突检查](../../src/hotkey_dialog.cpp#L99-L128)，[按键重复不会重启录音](../../src/key_route.cpp#L22-L33)。建议保留按一下开始、再按一下停录的默认操作，短句可选长按，松开只停录校准。鼠标方案后置，仅在轻音确认可编辑时提供入口。用浏览器双击选词、拖选、切窗和长按后松手验收，选字不误录，确认前零写入，切窗不写错位置。

## 模型下载时，告诉用户能否接着下

说吧[逐包显示体积与进度](https://github.com/henjicc/say-it/blob/v2.0.2/ui/src/components/onboarding/PackDownloadPanel.tsx#L61-L150)，未就绪时最多显示 99%。[暂停保留断点，取消清理未完成文件](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/providers/model_download.rs#L353-L385)，已完成文件保留。轻音[下载脚本](../../tools/download_models.ps1#L80-L118)已有续传、缓存和 SHA-256 校验，[设置页](../../src/engine_main.cpp#L1215-L1245)主要显示阶段和取消操作。

建议优先补上已下载量、总量、暂停与继续，单列「清除未完成下载」。保留[现有三种定稿模型](../../src/preferences_view.cpp#L261-L272)，在用户点击启用前就列出还要下载多大，已校验且可复用的包不计入。断网重启后检查支持续传的源只补剩余字节，须重下时明示原因。下载完成后分别显示校验和试加载，失败仍可使用[原模型](../../src/engine_main.cpp#L1183-L1214)。

## 可以直接加入验收的三个细节

**预览别跟着末尾几个字上下跳。** 说吧原生浮层[变大立即跟随，变小等尺寸稳定后再收](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/crates/overlay-core/src/indicator.rs#L451-L499)，[等待时间为 600 毫秒](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/crates/overlay-core/src/indicator.rs#L94)。轻音[已抑制不稳定的草稿字词](../../src/live_draft.hpp#L9-L41)，但[框高仍按每次显示内容重算](../../src/confirm_box.cpp#L41-L95)。可回放在两三行之间反复变化的草稿，测窗口位移次数。只推迟收小，文字照常更新，用户停录、取消和换屏立即响应。

**一条慢输入要能说清慢在哪。** 说吧开发模式[分开计时准备录音、等待识别、处理和输出](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dev_trace.rs#L72-L81)。轻音[已有模型可用耗时和停录校准耗时](../../src/engine_main.cpp#L965-L978)。建议在自愿试用里再列出按键到首个音频包、首个草稿、停录到可编辑和重试原因。日常输入额外看确认到回执，不把用户核对时间算给识别器。诊断只留时长、词数和状态，不附音频、词表和正文。

**在 Codex 里核对完整的三行指令。** 说吧在[单行原生写入和多行回退之间分流](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dictation/ime_bridge.rs#L60-L90)。轻音[编辑器允许换行](../../src/preferences_window.cpp#L447-L463)，[语音写入按 InsertTextAtSelection 返回值判断](../../src/tsf_service.cpp#L490-L509)，两者的写入路径有差别，轻音尚未证实会截断。建议在浏览器和 Codex 的多行输入框逐行核对「检查 rc.14」「不要改 README」「最后回复 Hello World」，另测确认瞬间切换编辑区。缺行、错窗、重复写入均单列。继续[保留回执不明的预览](../../src/engine_main.cpp#L732-L762)，由用户决定复制或重试。

## 需要取舍的部分

- **本地整理与语音编辑。** 说吧能[按场景选择整理强度](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/smart_text.rs#L251-L277)，还能[跳过处理](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dictation.rs#L2798-L2824)。说吧在[选区改写失败时会停止这次输入，保护原选区](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dictation.rs#L3350-L3374)。轻音可在预览编辑器里试做选中一段、重新说这一段、对照原文再采纳。保持原句可恢复，明确显示修改范围。用「先不要改」「从周二改到周三」检验否定词和改口后的日期。
- **数字和别名。** [v2.0.3 的数字规则](https://github.com/henjicc/say-it/blob/v2.0.3/src-tauri/src/providers/local_asr/itn.rs#L520-L567)考虑百分比与「三五天」等概数，[别名规则可设置排除词](https://github.com/henjicc/say-it/blob/v2.0.3/ui/src/views/LocalRulesPanel.tsx#L218-L237)。可借鉴它给数字转换配反例的方式。比如 Codex 中可以提示规范项目名，技术资料中的 Cortex 要能保留。日期、小数、版本号和否定词优先进入回归集，预览仍由用户决定。
- **停录和隐私。** [v2.0.2](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/application/dictation.rs#L2131-L2197) 在话音未落时多采 200 毫秒，[v2.0.3 源码](https://github.com/henjicc/say-it/blob/v2.0.3/src-tauri/src/application/dictation.rs#L2225-L2230)区分了 140 和 300 毫秒两种收尾时间。轻音[先停设备，再读完已交付的采样](../../src/engine_main.cpp#L2027-L2067)。先测刚说完就按键是否漏掉最后一个字，保持停录边界。不引入常开预录、自动读屏、完整听写历史或默认自动替换。有关[特定应用卡顿的用户反馈](https://github.com/henjicc/say-it/issues/14#issuecomment-7668257688)，维护者建议关闭上下文读取做对照，原因尚未证实。
- **定稿提速。** 说吧会在支持的模型上[拿同一句的预览做下一次解码的草稿](https://github.com/henjicc/say-it/blob/v2.0.2/src-tauri/src/providers/local_asr/mod.rs#L525-L600)。[作者测量](https://github.com/henjicc/say-it/blob/v2.0.2/docs/experience/本地Qwen3-ASR用预览结果做草稿验证解码.md)用的是 M4 与 Qwen3-ASR 1.7B。轻音用 Zipformer 做草稿，已有[停顿时提前计算定稿](../../src/sherpa_recognizer.cpp#L469-L512)。两个后端和模型不同，先测同机带专名时的尾部等待，再决定是否投入更换推理后端。

## 轻音本地回放记录

Windows x64，Intel Core Ultra 7 255H，MinGW GCC 16.2.0 Release。只编译现有 `voiceime_recognizer_smoke` 和 `voiceime_model_worker`，复用本地权重。使用 Windows.Media.SpeechSynthesis 的 Microsoft Huihui、Kangkang、Yaoyao 三种声音，默认语速，16 kHz 单声道 16 位 PCM，使用[现有测试工具](../../tools/recognizer_smoke.cpp#L56-L129)的 `--model qwen3` 和 `--hints-file`。每段用 `<observe>` 记录原始输出，目标词另按字面核对。工具通过仅表示流程检查通过。

8 句依次为「这个项目叫栖云工坊。」「请把这份材料交给沈嘉祺。」「沈佳琪今天下午要来。」「好的。」「不要。」「只检查原文，不要修改文件。」「明天下午三点半见，我带第二版。」「我先想一想。等一下，不要发送。」第一轮批量回放 24 段 × 3 种配置。第二轮对其中第 2、3、5 句用 `--realtime` 按每包 20 毫秒的节奏回放，9 段 × 4 种配置。共 108 次识别。最初通过 System.Speech 生成的两组语音内容完全重复，整轮作废。换用 Windows.Media.SpeechSynthesis 后，逐段核对 24 份 PCM 数据的 SHA-256 均不同，全文只计重新合成后的实验。

40 词甲表的前三个词组成短表。乙表仅把第二个词改为「沈佳琪」。

> 栖云工坊, 沈嘉祺, Codex, 轻音输入法, 深空, 极昼, 钛银, 星港计划, 禾木科技, 清风书院, 灵犀工作室, 白鹭小组, 林晓晨, 许嘉宁, 季雨桐, 肖语, 陈明宇, 云帆, 青山, 森屿, 沈奕辰, 北辰, 云栖, 陆晨曦, 远航, 晨光, 澄海, 智能助手, 纪要, 审阅, 校对, 李明, 星河, GitHub, Copilot, README, Claude, Cursor, Python, JavaScript

第二轮依次运行甲表、乙表、短表、空表。下表各列为[预定音频结束至识别工具取得结果](../../tools/recognizer_smoke.cpp#L97-L105)的毫秒数，※ 表示首次识别为空，走了短音频重试。所有「不要」最终均保留否定。空表、短表及乙表两个人名均输出「沈佳琪」，甲表均为「沈嘉祺」。

| 合成声音 | 句子简写 | 空表 | 3 词 | 40 词甲 | 40 词乙 |
| --- | --- | ---: | ---: | ---: | ---: |
| Huihui | 交给沈嘉祺 | 11 | 8 | 824 | 796 |
| Huihui | 沈佳琪要来 | 16 | 15 | 735 | 828 |
| Huihui | 不要 | 330 | 351 | 856 | 864 |
| Kangkang | 交给沈嘉祺 | 39 | 62 | 931 | 882 |
| Kangkang | 沈佳琪要来 | 80 | 111 | 960 | 885 |
| Kangkang | 不要 | 372 | 364 | 891 | 2412 ※ |
| Yaoyao | 交给沈嘉祺 | 13 | 124 | 931 | 701 |
| Yaoyao | 沈佳琪要来 | 70 | 178 | 730 | 721 |
| Yaoyao | 不要 | 376 | 358 | 2008 ※ | 667 |
| **9 段中位数** | | 70 | 124 | 891 | 828 |

每种组合只测一次，已有后台预计算，个别片段在音频送完时已接近完成。词数、内容、重试和本机负载都会影响耗时。数据只用于定位值得复测的情况，不代表真人口音、浮层出现时间、宿主实际写入延迟或说吧的表现。
