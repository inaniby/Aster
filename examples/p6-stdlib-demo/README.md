# P6 标准库演示（examples/p6-stdlib-demo）

第 0/1 批 12 文件（`stdlib-t/`）与 `main.t` 作为一个程序构建，
双载体（安卓窗口 + 安卓原生窗口）各一个 APK：

```sh
aster build-t-apk --carrier activity --package com.example.p6demo \
  --label P6标准库演示 --so-name p6demo --placeholder-externals \
  examples/p6-stdlib-demo/main.t stdlib-t/...（12 文件） \
  -o p6-demo-activity.apk
aster build-t-apk --carrier native ... -o p6-demo-native.apk
```

真机判据（只看功能）：启动后屏幕显示
`TD-P6 PASS sum=34 light=placeholder-false`。

- `sum=34`：对齐方式.居中（17）+ 组件可视状态.隐藏（8）+
  触摸手势.双击（9），跨文件常量真解析到定义。
- `light=placeholder-false`：真调用第 1 批方法
  颜色操作.是否为浅色（白色），纯 .t 方法体执行；其叶子
  取灰度值/取颜色红色值等是 `@code` 占位（P7 降解），
  `--placeholder-externals` 把占位定义为 trap 返回零值，
  结果为假。如实标注 placeholder，不冒充颜色逻辑正确。
- 清单应含存储卡/数据库类声明的权限
  （`@附加权限（安卓权限.文件权限_读取）` 等跨文件常量已解析为
  `android.permission.READ_EXTERNAL_STORAGE` 等）。

不带 `--placeholder-externals` 时构建 fail-closed（未解析外部
符号报错），这是旧形态，`tools/check-p6.sh` 有旧败新过回归。
