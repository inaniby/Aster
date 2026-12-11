包名 示例.开关语句
类 开关示例
    方法 试(x : 整数) : 整数
        @code
        synchronized (this) {
            assert x >= 0 : "negative";
            switch (x) {
                case 0:
                    return 0;
                default:
                    throw new IllegalArgumentException("x");
            }
        }
        @end
    结束 方法
结束 类
