包名 示例.成员方法
类 方法示例
    @code
    public static int twice(int x) throws IllegalStateException {
        return x * 2;
    }
    private String name() {
        switch (1) {
            case 1:
                return "one";
            default:
                return "other";
        }
    }
    public abstract void missing();
    public <T> T identity(T value) {
        return value;
    }
    @end
结束 类
