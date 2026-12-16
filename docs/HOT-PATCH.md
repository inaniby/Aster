# 开发期热补丁（dev hot-patch）设计与 v1 原型

2026-12-16，分支 `hot-patch`（基底 aster-t `780d3b1`）。目标：改一行到
手机上看到效果的感知延迟压到 OS 级。正式包路径不变：签名 v1+v2+v3
全签、默认事件、体积/性能口径都不动；热补丁只存在于显式
`--dev-hotpatch` 的开发包里。

## 1. 先量地板：2.3s 里什么能省

守护（serve-t-apk）模板口径（79 文件基本库 + 弹出提示窗口，
`ASTER_TIMING=1`，本机 1.5 核共享、load 偏噪，取量级）：

| 阶段 | 改一行 |
|---|---|
| parse-t / lower-t | ~3 / ~140 ms |
| binding-consume / archive-load / archive-read | ~54 / ~210 / ~20 ms |
| extra-java+validate / degrade-leaves | ~49 / ~58 ms |
| derive-peers+peer-dex / d8-convert | ~79 / ~100 ms |
| peer-bootstrap / bootstrap-parse / bootstrap-synth+parse | ~93 / ~430 / ~96 ms |
| codegen-entries-load / codegen-compile / write-object | ~44 / ~140 / ~20 ms |
| joint link 全段 | ~130 ms |
| dex-emit | ~6 ms |
| package+sign（压缩+全签+自验） | ~45 ms |
| **合计（守护内）** | **~1.4–1.9 s**（背景值 2.30 s 为合流前口径） |

结论先行：**跳过打包签名只省约 50 ms**。改一行的成本大头是全程序
阶段（bootstrap-parse、archive-load、lower-t、codegen、d8），不是
ZIP/签名。设备侧另有一段：`adb install -r`（传输+PackageManager+
dexopt+进程重启）通常数百 ms 到秒级，补丁直推+重启进程可省掉
安装段。所以热补丁分三档，v1 先落可验证的整库档，v2 才是真
「只重编改动函数」。

## 2. v1（已实现）：整 .so 补丁直推，重启进程，不重装

### 2.1 开发包：`--dev-hotpatch`

- 仅安卓窗口（activity）载体；安卓原生窗口 fail-closed 报错
  （框架按 manifest `lib_name` 在我们的代码运行前就加载包内库，
  再加载补丁会双份运行时）。
- 隐含 `--debuggable`（推送走 `run-as` 写应用私有目录）。
- 载体类新增 `public static synchronized hpLoad()` 与
  `hpLoaded` 标志：文件
  `/data/data/<包名>/files/hotpatch/lib<so名>.so` 存在则
  `System.load` 它，任何失败打 Log 并回退
  `System.loadLibrary` 包内库；不存在直接包内库。路径按包名
  烘焙（peer `<clinit>` 没有 Context 也能到达同一文件；
  `/data/data/<包名>` 是主用户视角的应用私有目录）。
- 全部原生加载点统一走 hpLoad：载体 `onCreate`、广播
  receiver `onReceive`（广播可为进程入口）、每个 peer 类的
  `<clinit>` 懒注册序言（框架先实例化 peer 时也只加载一份）。
  `hpLoaded` 先置位 + synchronized，多入口并发只加载一次。
- 坏补丁不能砖开发包：加载失败回退包内库；删掉补丁文件即
  完全恢复。补丁只在已安装的 debuggable 应用私有目录内，
  信任边界与 `run-as` 相同，不构成签名绕过——正式包不含
  加载器，安装仍走全签校验。

### 2.2 补丁产物：`--patch-so-only`

- 管线与打包构建完全一致地跑到 joint link 收敛（kept 集判定
  不变），只跳过 DEX 序列化、打包与签名，输出 .so 本体，
  并施加与打包相同的 `.symtab` strip。
- 因此补丁 .so 与同输入 APK 内的
  `lib/arm64-v8a/lib<so名>.so` **逐字节一致**（校验套件断言），
  不是另一套代码生成路径。
- 守护内生成：`build-t-apk --daemon-socket … --patch-so-only`
  即守护补丁请求，常驻对象/replay 照常工作（无改动 replay
  直接回写补丁字节）；resident peer-DEX 缓存键带载体名，
  dev/formal peer 类不串包。

### 2.3 推送：`tools/hotpatch-push.sh`

```
adb push patch.so /data/local/tmp/
adb shell run-as <包名> mkdir -p files/hotpatch
adb shell run-as <包名> cp /data/local/tmp/patch.so files/hotpatch/lib<so名>.so
adb shell am force-stop <包名>
adb shell am start -n <包名>/.TieDirectActivity
```

`--clear` 删补丁恢复包内库。进程重启是 v1 的语义：状态不保留，
与重装冷启一致，只是省掉传输 APK、PackageManager 安装、
dexopt 与签名校验段。

### 2.4 适用与回退矩阵（v1）

| 改动 | v1 补丁 | 说明 |
|---|---|---|
| 函数体/字符串/常量 | ✅ | .so 整体替换 |
| 新增/删除类、方法、字段 | ✅* | DEX 侧 peer 形状不变时；新 peer 类需重装 |
| @code 叶子/成员改动 | ⚠️ | 叶子体在 DEX，补丁 .so 不含；需重装（v3） |
| manifest/权限/资源/图标 | ❌ | 需重装 |
| 基本库改动 | ✅ | 同 .so 替换，编译侧仍全程序阶段 |

*判定靠人/工具比对：补丁与已装包的 DEX 形状不一致时行为未定义
（native 注册表按名绑定，缺失即 UnsatisfiedLink/陷阱）。v2 应由
守护比对 derive 指纹自动判定并回退全量安装，v1 先由推送脚本
要求显式包名、文档明示。

## 3. v2（设计，未实现）：函数槽位真热补丁，不重启

目标：只重编改动函数，守护内生成小补丁 .so，dlopen 后换槽，
进程与状态保留，编译侧跳过全部全程序阶段（地板转单函数
codegen + 小链接，量级十毫秒）。

### 3.1 前置：dev 构建的间接调用面

- `--dev-hotpatch` 构建时，用户/基本库函数的调用点改走槽位表
  （每函数一槽，初值=函数地址；调用 `adrp/ldr/blr`）。事件
  入口、peer 转发、协程恢复点同理走槽。正式构建保持直调，
  零成本。
- 主 .so 在 dev 构建导出全部符号（已有 `--export-all`），
  补丁 .so 以未定义引用链接运行时/全局/未改函数，dlopen 时
  由主库解析；新字符串字面量随补丁 .rodata 走。
- 补丁入口 `__aster_hp_apply(slotTable)`：校验 ABI 指纹
  （槽位表版本+函数签名哈希集）后逐槽原子替换；旧代码页
  不卸载（已在栈上的帧继续跑旧体，返回后新调用走新体，
  与 ART/JIT 去优化语义同类）。

### 3.2 守护侧：改动函数集

- 常驻守护已有逐文件解析与逐函数 codegen 缓存；补丁请求 =
  diff 改动文件 → 改动函数集 → 只对这些函数 codegen →
  小链接（复用自写链接器，输入为改动函数对象+槽位表符号）。
- 结构性改动自动回退 v1/重装：签名变化、字段布局变化、
  新增全局/类、@code 叶子、资源/manifest。回退判定用
  derive 指纹 + 函数签名哈希，fail-closed 命名原因。

### 3.3 风险与未决

- 静态初始化/全局构造已跑过：补丁改初始化逻辑不重跑，
  需文档明示或回退。
- 协程挂起帧持有旧函数续体：槽替换不影响已挂起帧（续体
  指针已捕获），语义可接受但需探针验证。
- TLS/线程局部、JNI 注册表（peer native 方法表）不在槽面
  内：改 peer 转发签名回退。
- 补丁累积：多次 dlopen 不卸载，开发会话内可接受；槽位
  指纹须含补丁序号防乱序应用。

## 4. v3（设计）：DEX 侧补丁

@code 叶子/成员体在 DEX。开发包可预埋 DexClassLoader 加载
`files/hotpatch/patch.dex`，但已加载 peer 类的方法体不可
替换（ART 无 redefine 公开 API，JVMTI 仅 debuggable 且
`redefineClasses` 对结构限制严）。现实路径：叶子调用改走
native 槽位分发（v2 槽面覆盖 leaf glue），DEX 体变更回退
重装；或把叶子体迁 native。先不做。

## 5. v1 实测（2026-12-16）

主机（模板口径，守护，load ~1.5 偏噪）：dev 冷 17.6 s、
无改动 replay 41 ms（补丁）/23 ms（正式）、改一行补丁
2.49/2.21 s、改一行正式包 2.39 s。编译侧补丁只省
dex-emit+package+sign 约 50 ms 量级，与第 1 节地板分析
一致；全程序阶段是 v2 的靶子。

真机（NX789J，SDK 36，文件下载路线 sha 一致后安装，
模拟次屏启动、主屏前台 Aura 前后不变，验完卸载+关次屏）：

- dev 包安装 380 ms，`DEBUGGABLE` 确认；启动后
  `/proc/<pid>/maps` 为包内 `lib/arm64/libtmpl.so`。
- 补丁推送+force-stop+重启 **333 ms**，maps 换为
  `/data/data/com.example.hp_template/files/hotpatch/libtmpl.so`，
  进程正常。对比重装+重启 **804 ms**，设备侧约省 470 ms
  且不走 PackageManager/dexopt/签名校验。
- 坏补丁（垃圾文件）重启：Log `AsterHotPatch` 告警，
  回退包内库，进程正常——坏补丁不砖开发包。
- 未验：Toast 文案截图（次屏截图链路未通，以 maps 加载
  路径+进程存活为判据）、广播入口/框架先实例化 peer 入口
  的真机路径（主机 dex 结构已断言 hpLoad 调用点）、
  多用户（路径烘焙主用户 `/data/data`）。

## 6. 安全与正式包不变式

- 加载器仅 `--dev-hotpatch` 生成；正式包 DEX 不含 hpLoad/
  hotpatch 路径（校验套件断言），签名/默认事件/裁剪口径
  不动，正式包字节与改动前一致（同输入比对断言）。
- 补丁文件位于应用私有目录，其他应用不可写；debuggable
  本身即开发信任边界。
- `--patch-so-only` 产物不签名、不成包，不能安装；它只是
  已签名开发包内部的库替换件。
