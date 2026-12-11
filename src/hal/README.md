# P5c HAL（src/hal）

llm.asm 8 函数 HAL 表 + M2 smoke 的 .ast 实现（MASTER-PLAN P5c，
S4-HAL-1–13 全按推荐 (a)，实现语言 .ast 即 S4-AT-29，不照设计稿
C 形态）。上层只调 `td_hal_*` wrapper；实现函数
`td_hal_impl_common_*` / `td_hal_impl_android_native_*` /
`td_hal_impl_android_activity_*` / `td_hal_impl_linux_elf_*`
不许被上层直调。

文件：`td_hal_common.ast`（ABI 布局、三张 ops 表、目标描述符表、
错误槽、wrapper、alloc/copy/wait/query 共用实现）、
`td_hal_android_native.ast`（安卓原生窗口 driver）、
`td_hal_android_activity.ast`（安卓窗口 driver）、
`td_hal_linux_elf.ast`（Linux ELF 预留）、`td_hal_m2.ast`（M2）。
build-t-apk 把五件随 runtime 单源拼合进 .so（`--no-runtime`
保持 P4 纯 bootstrap）；目标 manifest 在仓库根 `targets/*.mk`。

## ABI 契约

- 错误码：OK0 E_UNSUPPORTED1 E_NOTIMPL2 E_NOMEM3 E_TIMEOUT4
  E_BADARG5 E_NO_WINDOW6 E_NO_JVM7 E_IO8。last-error 槽，成功
  不清除。probe 返回描述符 ptr/NULL；init/copy/submit/
  wait_fence/fill_launch/query_info 返回 1/0；alloc 返回 ptr/NULL。
- `td_hal_ops_t` 64B 八槽序：probe/init/alloc/copy/submit/
  wait_fence/fill_launch/query_info。表符号
  `td_hal_ops_table_android_native` /
  `td_hal_ops_table_android_activity` / `td_hal_ops_table_linux_elf`；
  `td_hal_ops_table` 当前表 ptr 全局，`td_hal_current_target`
  当前描述符 ptr 全局。wrapper 空表/空槽返回 E_NOTIMPL 不崩；
  init 幂等（已 init 同目标再 init 返回 1 不重跑）、失败
  fail-closed。
- 目标描述符 48B/条：target_id+0、flags u32+8（bit0 需 DEX /
  bit1 需 surface / bit2 有标题栏 / bit3 预留 ELF）、pad+12、
  name+16、arch+24、ops+32、reserved+40。`td_hal_targets`
  共 4 条：android-native-aarch64（flags 2）、
  android-activity-aarch64（flags 5）、linux-elf-aarch64
  （flags 8）、NULL 结尾条。
- `td_hal_info_t` 128B：target_id+0 carrier+8 arch+16
  sdk_api u64+24 win_w+32 win_h+40 win_format u32+48
  flags u32+52（bit0 有窗口/bit1 有输入泵/bit2 有 DEX/
  bit3 有标题栏）frames_submitted+56 frames_presented+64
  alloc_bytes+72 last_error u32+80 reserved 清零。
- ctx 64B：target_id+0 carrier+8 env+16 activity+24
  native_activity+32 window+40 flags u32+48。
- work/prog 64B：kind u32+0（1=write_pattern，2=frame）
  surface_kind u32+4（0=window，1=surface_view）out+8
  count u64+16 base u64+24 sem+32 callback+40 user+48。
- launch 96B：kind u32+0 surface_kind u32+4 width i64+8
  height+16 format i64+24 dispatch+32 dispatch_count u64+40
  sem+48 work+56 target+64 reserved 清零。
- wrapper 符号：td_hal_probe/init/alloc/copy/submit/wait_fence/
  fill_launch/query_info/free/last_error/select_target/
  on_frame_presented/m2_start/m2_run_host/m2_run_device。

## 表落盘形态

ops 表与描述符表是地址值聚合全局（函数名/字符串/`&global`
字段），编译器为其生成数据重定位：.so 里表在 .data，文件字节
即 link-time 地址，每槽一条 R_AARCH64_RELATIVE（addend=目标
符号地址），独立校验可从字节+重定位证明每槽指向预期 impl、
描述符字符串/ops 指针正确、NULL 结尾无重定位。共用实现
（alloc/copy/wait/query）三表同槽指向同一
`td_hal_impl_common_*`；probe 三 driver 各有 impl（内部共用
扫表）。`tools/p5c/check_hal_tables.py` 是本分支的独立字节
核对（含置零一槽的变异复现：`--mutate` 后核对 FAIL 并点名
槽位）；全量校验器在 src/verify（另一 worker）。

## 认领表（.ast runtime 逐项确认）

| HAL | 安卓原生窗口 | 安卓窗口 | Linux ELF |
|---|---|---|---|
| probe | 自有 impl 扫 `td_hal_targets` | 同左 | 同左（命中） |
| init | `td_input_init(native_activity)` + `td_activity_init(env, clazz)`，后者返回 0 → E_NO_JVM；捕获 SDK_INT | `td_activity_init(env, activity)` + UI 线程捕获 Choreographer 实例全局引用与 postFrameCallback 方法 id，任一步失败 E_IO fail-closed | E_NOTIMPL（null ctx E_BADARG） |
| alloc | common：malloc + 记账，bit0 清零/bit1 页对齐/其余位 E_BADARG，`td_hal_free` 校验 magic 扣账 | 同左 | 同左 |
| copy | common：memcpy + STLR 屏障，0 字节 no-op，空指针/重叠 E_BADARG | 同左 | 同左 |
| submit kind1 | common write_pattern 同步执行 + 信号量 | 同左 | E_NOTIMPL |
| submit kind2 | `td_hal_native_window()`（真原生窗口优先，否则 SurfaceView surface 经 `ANativeWindow_fromSurface` 包装，见下）+ `td_draw_first_frame(window)`，unlockAndPost 成功（返回 1）后才计 presented；无窗口/无有效 surface E_NO_WINDOW，画失败 E_IO 且失效缓存窗口供重试重取 | Choreographer `postFrameCallback(activity)` 立即返回，DEX doFrame(J) → `td_hal_on_frame_presented` 计 presented + 信号量；一帧在途再 submit E_IO | E_NOTIMPL |
| wait_fence | common：短自旋 + 条件变量（CLOCK_MONOTONIC）挂起，必须超时，timeout=0 只查一次 | 同左 | 同左 |
| fill_launch | ANativeWindow 几何（libandroid dlopen 探针 getWidth/getHeight/getFormat）+ format（缺省 RGBA_8888=1） | DEX dispatch 对应表（10 条 forwarding native ↔ TD_EVENT_*，含 nativeOnUiResume/nativeOnFrame 事件 0） | E_NOTIMPL |
| query_info | common：计数/记账/last_error 真实值，窗口几何同 fill_launch，flags bit0 有窗口/bit1 已 init | common；flags bit2\|bit3，win_w/h/format=0（见偏差） | common；flags 0 |

`td_event_fire` 不进 HAL。载体 DEX：TieDirectActivity 实现
`java/lang/Runnable`（run()V → nativeOnUiResume，补 r6
Handler.post(activity) 的既有假设）与
`android/view/Choreographer$FrameCallback`（doFrame(J)V →
nativeOnFrame）；bootstrap 供给 Java 符号 fallback
（nativeOnUiResume → td_on_ui_resume，nativeOnFrame →
td_hal_on_frame_presented），`--no-runtime` 时为 log/no-op。

接线顺序：安卓原生窗口在 ANativeActivity_onCreate 选
android-native-aarch64 走 HAL init（已认领 td_input_init +
td_activity_init），DEX nativeOnActivityCreate 不再直调
td_activity_init，只在 HAL ok 时跑创建完毕事件；安卓窗口在
nativeOnActivityCreate 选 android-activity-aarch64。init 失败
打印 `TD-HAL INIT FAIL <code>` 且不跑创建完毕事件。
`.t` 原语 `运行平台自检` 启动 M2 线程（td_hal_m2_start）
立即返回，未知 external 仍 fail-closed。

## M2

`td_hal_m2_run_device` 九步（256、i*3+0x1000、1024、5000 逐字）：
probe/init（幂等）/alloc/write 经 submit+wait/copy/wait/256
逐项比对（期望现算，不共用 pattern 生成捷径）/fill+submit 帧
并 wait 呈现（原生窗口未就绪在 5000ms 内重试）/query
alloc_bytes==0。成功只认 `TD-M2 PASS <target_id>`，失败
`TD-M2 FAIL <step> <code>` + query 快照（td_log 落 logcat +
test-log.txt）。verdict 必达（第一轮真机无 verdict 后加）：每步
先打一行 `TD-M2 step <n> <name>`（另有 step start/thread、
step 7 retry code=），PASS 行仍是唯一判据；verdict 原子抢占
只落一行，watchdog 线程 8000ms 无 verdict 落
`TD-M2 FAIL <当前step> 4`（E_TIMEOUT）+ trylock 快照（快照
拿不到也不挡 FAIL 行）；pthread_create 失败直接落 FAIL。所有失败路径先 free 两块缓冲
再落 FAIL 快照（快照 alloc_bytes=0；watchdog 除外，它不能 free
挂死线程的缓冲）。
第一轮根因不在 HAL：bootstrap 按定义事件签名表找创建完毕
（示例无签名声明）静默回退布局文本，事件体从未执行；现按
lowering 导出的 handler 记录接线，check-p5c 有 BL 字节证明
+ 旧包 FAIL 腿。`td_hal_m2_run_host(target_id)`：probe 三目标
+ 未知目标、init 零 ctx 预期错误码、alloc/write/copy/wait/
query、fill/submit 未 init 预期错误码、256/256、
alloc_bytes==0，打印 `TD-M2-HOST PASS <target_id>`。
示例 `examples/hal-m2/main.t`；检查 `tools/check-p5c.sh`。

## 偏差与风险（如实记录，不冒充）

- 安卓窗口 query 的 win_w/win_h/win_format 为 0：该载体无
  ANativeWindow，几何要经 Java View 读，v1 未认领。
- surface_kind 字段 submit/fill 仍不区分；但安卓原生窗口的帧目标
  本身就是 SurfaceView surface（DESIGN §5.3/§5.4）：载体 DEX
  `takeSurface(null)` 保 View 自绘、`td_on_native_window_created`
  永不触发。第三轮真机证伪第二轮前提：AOSP NativeActivity.java
  只 setContentView 一个普通 NativeContentView，树里从来没有
  SurfaceView（窗口 surface 经 getWindow().takeSurface(this)
  交给它，载体又 null 掉），且第二轮 WRAP_CONTENT 高的 TextView
  条落在标题栏下不可见。现 bootstrap 原生档自建 SurfaceView
  （MATCH_PARENT、holder setFormat RGBA_8888、VISIBLE，
  addContentView），TextView MATCH_PARENT + VISIBLE +
  bringToFront 叠在其上（SurfaceView 层在窗口 surface 之下，
  画帧盖不住文本），show 结果经 td_log 进 test-log；driver 经
  JNI（activity→getWindow→getDecorView→findViewById(16908290)
  →遍历子 View IsInstanceOf 找 SurfaceView，找不到再从
  decorView 兜底→getHolder→getSurface→isValid）+
  `ANativeWindow_fromSurface`（探针槽 20，release 槽 21，缓存
  复用，setBuffersGeometry RGBA_8888 后画帧）；每步失败打一行
  节流 td_log（`hal acquire fail <码> <步名> extra=`，码 1–12）
  加一次性 `hal view tree: content children=N [i]=类名` 实况。
  安卓窗口档 bootstrap 仍 `setContentView`，不走此路。View 树
  遍历在 M2 线程做（非 UI 线程读层级）是真机验证点。
- 安卓原生窗口 submit kind2 同步 lock/draw/unlockAndPost：
  这就是该载体的提交本身，presented 只在 post 成功后计；
  不是异步队列。
- 原生 init 把 td_activity_init 提前到 ANativeActivity_onCreate
  （takeSurface(null) 之前）：Handler 创建/RegisterNatives
  探针式注册应可承受，真机验证点。
- Choreographer 捕获在 init 的 UI 线程完成（getInstance 绑定
  调用线程 Looper）；submit 从 M2 线程 postFrameCallback，
  doFrame 回调置 presented——真机验证点。
- Linux ELF 只预留：probe 命中，init/fill/submit E_NOTIMPL，
  无 ELF 入口/argv/stdout 语义。
- alloc 记账头 64B 在 user 指针前；free 外来指针靠 magic
  拒绝（E_BADARG），不是完整堆校验。
- minSdk 保持 26；带 tls 的 .so 在老设备的问题与 P5 结论
  相同，不在 HAL 层处理。
