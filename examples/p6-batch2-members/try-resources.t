包名 示例.资源容错
类 资源示例
    方法 读() : 逻辑型
        @code
        try (java.io.FileInputStream in = new java.io.FileInputStream("x")) {
            return in.read() >= 0;
        } catch (java.io.IOException | RuntimeException e) {
            return false;
        }
        @end
    结束 方法
结束 类
