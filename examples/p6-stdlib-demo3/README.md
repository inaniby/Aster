# P6 第三段标准库演示

42 文件程序（第 0/1 批 12 文件 + 第二段可 lowering 的 7 文件 +
第三段 @code 成员片段扩展后可 lowering 的 23 文件）与 `main.t`
双载体构建，见 `tools/check-p6-batch2-members.sh`。

真机判据（只看功能）：安卓窗口与安卓原生窗口两包分别安装启动，
屏幕应显示
`TD-P6B3 PASS total=42 field=42 const=34 placeholder=@code-leaves`。
total 为变量长数组长度头真值，field 为 @code 成员字段真存储，
const 为跨文件常量。程序内 @code 叶子（含成员方法体）仍是
占位 trap（P7），演示不调用它们。点按/返回/切后台不崩即可。
真机结果以 P6-LOG.md 第三段为准。
