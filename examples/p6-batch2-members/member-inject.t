包名 示例.成员注入
// P6 第三段：@code 成员片段进类模型。静态/实例字段有真存储
// （.t 写入再读回应为 42），Java 方法体仍是占位 trap（返回零值，
// 须 --placeholder-externals 显式开关），签名登记
// binding:code-member。断言不成立就解引用空数组使进程崩溃，
// qemu 退出码 0 即成立。
类 注入检查
    @code
    private static int counter;
    private int value;
    public static int javaTwice(int x) {
        return x * 2;
    }
    @end
    @静态
    方法 计算() : 整数
        counter = 40
        变量 对象 : 注入检查 = 创建 注入检查
        对象.value = 2
        // Java 方法体占位 trap 返回零值；不带
        // --placeholder-externals 时构建 fail-closed。
        返回 counter + 对象.value + javaTwice(21)
    结束 方法
    @静态
    方法 断言() : 整数
        如果 计算() != 42 则
            变量 空数组 : 整数[]? = 空
            返回 空数组[0]
        结束 如果
        返回 42
    结束 方法
    @静态
    变量 校验 : 整数 = 断言()
结束 类
