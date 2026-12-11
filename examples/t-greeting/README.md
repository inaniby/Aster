# P4 问候程序（.t）

最小形态：`创建完毕` 事件调用 P4 载体原语 `显示问候`，driver 合成的
bootstrap 经 JNI 创建 TextView 显示文本；布局记录（内容/宽度=-1/高度=-2，
.t 编码）与 `@附加权限`/`@附加清单`（默认节点 application）由
binding/manifest 模块消费。完整活动/文本框标准库在 P6。

P5 R8 起 build-t-apk 默认把 .ast 运行时（src/runtime/common+r1..r8
单源拼合）一起编进 .so：安卓原生窗口走 `td_input_init`、安卓窗口走
`td_activity_init`（回调接线/RegisterNatives/输入泵/任务桥都在运行时里），
问候显示仍由 bootstrap 完成。`--no-runtime` 回到 P4 纯 bootstrap 形态；
`--runtime-dir <dir>` 指定运行时源码目录。

构建（双载体各一个 APK）：

```sh
aster build-t-apk --carrier activity --package com.example.greeting \
  --label 问候 --so-name greeting examples/t-greeting/main.t -o greeting-activity.apk
aster build-t-apk --carrier native --package com.example.greeting \
  --label 问候 --so-name greeting examples/t-greeting/main.t -o greeting-native.apk
```

真机验收：安装后打开，屏幕中央显示「你好 TieDirect」大字（标题栏在）；
点按屏幕不崩溃；按返回键退出应用（运行时 BACK finish，P4 形态是吞掉）；
切后台再回来不崩溃。logcat 过滤 `AsterP4` 应见 nativeOnActivityCreate
与 greeting TextView installed，过滤 `TieDirect` 应见运行时注册日志。
