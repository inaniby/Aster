包名 示例.方法引用
类 引用示例
    方法 试()
        @code
        Object a = java.util.Arrays.stream(new String[0]).toArray(String[]::new);
        Object b = String::valueOf;
        @end
    结束 方法
结束 类
