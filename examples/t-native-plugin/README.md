# .t 原生插件示例（example.t-native-hello）

作者只写 .t，零 C 概念：类 `原生插件` + `@静态 方法 调用(操作: 文本, 参数: 文本): 文本`
收发 JSON 文本，`@静态 方法 标识(): 文本` 可选（缺省用 `--native-plugin <id>`）。
宿主回调 `原生宿主.调用(操作, 参数)`，抛错 `原生宿主.抛出异常(信息)` 后立即返回
（shim 转非零返回 + 错误文本；未知操作必须抛错）。

构建（`--rope` 目录内 .t 递归排序带入；JSON 绳包在本目录 `rope/`，
Linux 基本库子集走 `stdlib-t-linux/`，gc 按契约符号裁剪）：

```sh
aster build-t --so --soname plugin.so --strip \
    --native-plugin example.t-native-hello \
    --rope examples/t-native-plugin/rope \
    --rope stdlib-t-linux \
    examples/t-native-plugin/main.t -o plugin.so
```

产物只导出契约三符号 `tiehuxer_native_query_v1` /
`tiehuxer_native_call_v1` / `tiehuxer_native_set_host_v1`，
其余符号不进 `.dynsym`。通用共享库可用 `@导出([[c_name]])` 加在
`@静态` 方法上（参数限 指针/整数/长整数，返回 整数/长整数/指针/空）。

验证：`sh tools/check-t-native-plugin.sh [aster-binary]`
（`ASTER_OLD=<旧 aster>` 时另跑旧包 FAIL 腿）。
