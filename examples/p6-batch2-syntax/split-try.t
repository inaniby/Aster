包名 示例.跨块容错
类 跨块示例
    方法 试() : 逻辑型
        @code
        try {
        @end
        返回 真
        @code
        } catch (Exception e) {
            return false;
        }
        @end
    结束 方法
    方法 试二() : 逻辑型
        @code
        try {
            java.util.List<String> list = new java.util.ArrayList<>();
        @end
        返回 真
        @code
        } catch (Exception e) {
            return false;
        }
        @end
    结束 方法
结束 类
