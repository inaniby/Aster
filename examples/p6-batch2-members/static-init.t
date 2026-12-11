包名 示例.静态初始化
类 初始化示例
    @code
    private static int value;
    static {
        value = 42;
    }
    {
        value = value + 1;
    }
    @end
结束 类
