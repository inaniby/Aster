# HAL M2 平台自检（.t）

P5c M2 smoke：`创建完毕` 显示文本，并调用 `运行平台自检` 原语启动
M2 线程（`td_hal_m2_start`，立即返回）。M2 在线程里按 DESIGN §6.3
九步走完 8 个 HAL 函数：probe / init（幂等）/ alloc 两块 1024 /
submit write pattern（256 项，`i*3+0x1000`）+ wait / copy / wait
5000ms / 256 逐项比对 / fill_launch + submit 一帧并 wait 呈现 /
query（`alloc_bytes==0`）。

构建（双载体各一个 APK）：

```sh
aster build-t-apk --carrier activity --package com.example.halm2 \
  --label 平台自检 --so-name halm2 examples/hal-m2/main.t -o hal-m2-activity.apk
aster build-t-apk --carrier native --package com.example.halm2 \
  --label 平台自检 --so-name halm2 examples/hal-m2/main.t -o hal-m2-native.apk
```

真机验收（P5c 出口，主机绿不算）：双载体各装一个，打开后屏幕显示
「HAL M2 自检中」；logcat / 应用私有 `test-log.txt` 里只认一行
`TD-M2 PASS android-activity-aarch64`（安卓窗口包）或
`TD-M2 PASS android-native-aarch64`（安卓原生窗口包）。失败打印
`TD-M2 FAIL <step> <code>` + query 快照（flags/submitted/presented/
alloc_bytes），HAL init 失败另有 `TD-HAL INIT FAIL <code>` 且不跑
创建完毕事件。每步另有 `TD-M2 step <n> <name>` 诊断行（PASS 行
仍是唯一判据）；8000ms 无 verdict 由 watchdog 落
`TD-M2 FAIL <step> 4`。注意 `test-log.txt` 每次启动截断重开：
复测须在同一次运行内取日志，重开应用会覆盖上一轮日志。
