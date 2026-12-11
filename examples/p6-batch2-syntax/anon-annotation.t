包名 示例.匿名注解
类 匿名示例
    方法 试(数组 : 整数[])
        @code
        java.util.Arrays.sort(#数组, new java.util.Comparator<Integer>() {
            @Override
            public int compare(Integer o1, Integer o2) {
                return 0;
            }
        });
        @end
    结束 方法
结束 类
