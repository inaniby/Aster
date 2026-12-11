包名 示例.嵌套类
类 嵌套示例
    @code
    private class Listener implements android.view.View.OnClickListener {
        @Override
        public void onClick(android.view.View view) {
        }
    }
    public enum Kind {
        SMALL, LARGE
    }
    public interface Callback {
        void done(int code);
    }
    @end
结束 类
