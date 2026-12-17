# Aster Linux 基本库（.t）

自写实现，结绳语法；API/形态参考结绳 Linux 基本库，不含其自带
（含 C++ 的）实现。当前范围：控制台文本输出。

## 接法

```sh
aster build-t --linux examples/t-linux/main.t -o /tmp/hello
qemu-aarch64 /tmp/hello   # 或在 aarch64 Linux 终端直接运行
```

`--linux` 自动带入本目录的 `控制台.t`（从当前目录或编译器所在
目录向上查找 `stdlib-t-linux/`）；也可以显式传文件：

```sh
aster build-t stdlib-t-linux/控制台.t examples/t-linux/main.t -o /tmp/hello
```

入口约定：`类 启动类` 的 `方法 启动方法()`（实例方法或 `@静态`
均可，无参数）。`build-t` 合成 `main`：实例化启动类后调用
启动方法，退出码 0。没有启动类时保持原行为（合成返回 0 的 main）。

## API

- `控制台.输出(文本)` — 写标准输出，不加换行
- `控制台.输出行(文本)` — 写标准输出并加换行
- `控制台.输出错误(文本)` / `控制台.输出错误行(文本)` — 标准错误

实现：`控制台.t` 调用编译器内建 `Linux写文本(fd, 文本)`，
lowering 生成 `__aster_cn_t_linux_write_text`，循环调用原生
`write` 系统调用直到写完（处理部分写；空文本不写）。零 libc。
