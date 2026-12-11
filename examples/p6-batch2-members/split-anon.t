包名 示例.跨块匿名类
类 跨块示例
    @嵌入式代码
    方法 提交()
        @code
        java.util.concurrent.Executors.newCachedThreadPool().execute(new Runnable() {
            @Override
            public void run() {
        @end
    结束 方法
    @嵌入式代码
    方法 结束提交()
        @code
            }
        });
        @end
    结束 方法
结束 类
