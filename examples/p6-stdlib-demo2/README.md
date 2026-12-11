# P6 第二段标准库演示

19 文件程序（第 0/1 批 12 文件 + 第二段可 lowering 的 7 文件：
安卓_APK操作、JVM_ZIP文件、JVM_基本数据结构、JVM_多线程数据结构、
安卓_系统操作工具、安卓_可视化组件_动画、结绳_加解密工具）与
`main.t` 双载体构建，见 `tools/check-p6-batch2.sh`。

真机判据（只看功能）：安卓窗口与安卓原生窗口两包分别安装启动，
屏幕应显示
`TD-P6B2 PASS total=42 const=34 b64=64 coord=7 placeholder=@code-leaves`。
total 为数组长度头 + 字符串拼接真值，const 为跨文件常量，
b64 为加解密操作.Base64编码集长度，coord 为坐标多元转换。
程序内 @code 叶子仍是占位 trap（P7），演示不调用它们。
点按/返回/切后台不崩即可。真机结果以 P6-LOG.md 第二段为准。
