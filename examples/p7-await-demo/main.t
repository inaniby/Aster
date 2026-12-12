// P7f 等待同步调用 + @前缀代码/@后缀代码 + 网络成对块演示：
//   流程（@异步方法）在主线程启动后立即返回（记录 1、2），
//   等待 同步计算(41) 在工作线程执行（放行后记录 3、
//   工作线程标记=0），恢复回调用线程（记录 4、
//   恢复线程标记=1），结果 42；顺序码 1234 证明真挂起/
//   恢复次序。失败流程 等待 同步抛错（叶子真抛 Java
//   异常）后任务失败码 -15、等待后记录 9 不执行。
//   网络成对块 GET异步请求 ... 取网络请求结果 ... 
//   结束网络请求：工作线程填充结果、回调回主线程，
//   文本 p7f-ok（迷你网络请求与基本库同形，httpRequest
//   返回固定字节，不发真请求）。前缀/后缀四类进 DEX
//   peer（abstract/final/implements Runnable/
//   extends Handler），套件独立解析断言。
// 全部真值吻合才显示 TD-P7F PASS（带实际值），FAIL 带
// 全部实际值。探针（运行Peer自检）先跑且不污染：异步
// 方法不转发、同步计算 dummy 小参数直接返回、无条件
// 抛错叶子只登记不调用；顺序码在自检后清零。判定在
// 网络回调启动的异步方法内延迟后做，显示走 Activity
// 全局引用（P7e 教训）。
包名 示例.P7等待演示

类 等待盒
    变量 顺序码 : 整数
    变量 放行标志 : 整数
    变量 工作线程标记 : 整数
    变量 恢复线程标记 : 整数
    变量 结果值 : 整数
    变量 网络文本 : 文本 = [[]]
    变量 失败任务 : 任务<整数>

    方法 记录(数字 : 整数)
        顺序码 = 顺序码 * 10 + 数字
    结束 方法

    方法 是否主线程() : 整数
        code return Thread.currentThread() == android.os.Looper.getMainLooper().getThread() ? 1 : 0;
    结束 方法

    方法 同步计算(参数 : 整数) : 整数
        如果 参数 < 10 则
            返回 参数 + 1
        结束 如果
        变量 计数 : 整数 = 0
        循环(放行标志 == 0 且 计数 < 200000000)
            计数 = 计数 + 1
        结束 循环
        记录(3)
        工作线程标记 = 是否主线程()
        返回 参数 + 1
    结束 方法

    方法 同步抛错() : 整数
        code throw new RuntimeException([[p7f-probe]]);
    结束 方法

    @异步方法
    方法 流程() : 整数
        变量 值 : 整数 = 等待 同步计算(41)
        记录(4)
        恢复线程标记 = 是否主线程()
        结果值 = 值
        返回 值
    结束 方法

    @异步方法
    方法 失败流程() : 整数
        变量 值 : 整数 = 等待 同步抛错()
        记录(9)
        返回 值
    结束 方法

    @异步方法
    方法 判定(分数 : 整数)
        等待 延迟任务(200)
        变量 失败码 : 整数 = 失败任务.错误码
        如果 分数 > 0 且 顺序码 == 1234 且 结果值 == 42 且 工作线程标记 == 0 且 恢复线程标记 == 1 且 失败码 == -15 且 网络文本 == [[p7f-ok]] 则
            变量 通过行 : 文本 = [[TD-P7F PASS score=]] + 整数到文本(分数)
            通过行 = 通过行 + [[ order=1234 result=42 worker=0 resume=1 fail=-15 net=p7f-ok]]
            显示问候(通过行)
        否则
            变量 失败行 : 文本 = [[TD-P7F FAIL score=]] + 整数到文本(分数)
            失败行 = 失败行 + [[ order=]] + 整数到文本(顺序码)
            失败行 = 失败行 + [[ result=]] + 整数到文本(结果值)
            失败行 = 失败行 + [[ worker=]] + 整数到文本(工作线程标记)
            失败行 = 失败行 + [[ resume=]] + 整数到文本(恢复线程标记)
            失败行 = 失败行 + [[ fail=]] + 整数到文本(失败码)
            失败行 = 失败行 + [[ net=]] + 网络文本
            显示问候(失败行)
        结束 如果
    结束 方法
结束 类

// 迷你网络请求：与基本库 安卓_网络相关.t 同形的嵌入式
// 成对块（GET/POST 双开共用一闭 + 裸变量结果），
// httpRequest 返回固定字节代替真请求。
@全局类
类 网络请求
    @code
    public static java.util.concurrent.ExecutorService cachedThreadPool;
    @end

    @静态
    @嵌入式代码
    方法 GET异步请求(网址 : 文本, Cookie : 文本 = 空, 编码 : 文本 = [[UTF-8]])
        @code
        String httpGetUrl = #网址;
        String httpGetCookie = #Cookie;
        String httpGetCharset = #编码;
        String httpRequestMethod = "GET";
        #cls<网络请求结果> httpGetResult = new #cls<网络请求结果>();
        Runnable httpGetCallback = new Runnable() {
            @Override
            public void run() {
        @end
    结束 方法

    @静态
    @嵌入式代码
    方法 POST异步请求(网址 : 文本, Cookie : 文本 = 空, 编码 : 文本 = [[UTF-8]])
        @code
        String httpGetUrl = #网址;
        String httpGetCookie = #Cookie;
        String httpGetCharset = #编码;
        String httpRequestMethod = "POST";
        #cls<网络请求结果> httpGetResult = new #cls<网络请求结果>();
        Runnable httpGetCallback = new Runnable() {
            @Override
            public void run() {
        @end
    结束 方法

    @静态
    @嵌入式代码
    方法 取网络请求结果() : 网络请求结果
        code httpGetResult
    结束 方法

    @静态
    @嵌入式代码
    方法 结束网络请求()
        @code
        }
        };
        if (#cls<网络请求>.cachedThreadPool == null) {
            #cls<网络请求>.cachedThreadPool = java.util.concurrent.Executors.newCachedThreadPool();
        }
        #cls<网络请求>.cachedThreadPool.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    httpGetResult.bytes = #cls<网络请求>.httpRequest(httpGetResult, httpGetUrl, httpGetCookie, httpGetCharset, httpRequestMethod);
                    httpGetResult.text = new String(httpGetResult.bytes, httpGetCharset);
                } catch (Exception e) {
                    httpGetResult.resCode = -1;
                    httpGetResult.text = e.toString();
                }
                if (Thread.currentThread() == android.os.Looper.getMainLooper().getThread()) {
                    httpGetCallback.run();
                } else {
                    new android.os.Handler(android.os.Looper.getMainLooper()).post(httpGetCallback);
                }
            }
        });
        @end
    结束 方法

    @code
    public static byte[] httpRequest(#cls<网络请求结果> result, String url, String cookie, String charset, String method) throws java.io.IOException {
        result.resCode = 200;
        return "p7f-ok".getBytes(charset);
    }
    @end
结束 类

类 网络请求结果
    @code
    public int resCode;
    public String text;
    public byte[] bytes;
    @end

    方法 到文本() : 文本
        code return text;
    结束 方法

    方法 是否请求成功() : 逻辑型
        code return resCode >= 200 && resCode < 300;
    结束 方法
结束 类

// 前缀/后缀机械映射四类（DEX 断言在套件）。
@前缀代码([[abstract]])
类 抽象盒
    方法 取值() : 整数
        code return 7;
    结束 方法
结束 类

@前缀代码([[final]])
类 定型盒
    方法 取值() : 整数
        code return 5;
    结束 方法
结束 类

@后缀代码([[implements Runnable]])
类 可运行盒
    @code
    public void run() {
    }
    @end

    方法 取值() : 整数
        code return 6;
    结束 方法
结束 类

@导入Java([[android.os.Handler]])
@后缀代码([[extends android.os.Handler]])
类 处理器盒
    方法 取值() : 整数
        code return 8;
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="P7f 等待演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    变量 盒 : 等待盒

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        盒 = 创建 等待盒()
        盒.记录(1)
        变量 任务对象 : 任务<整数> = 盒.流程()
        盒.记录(2)
        盒.放行标志 = 1
        盒.失败任务 = 盒.失败流程()
        网络请求.GET异步请求([[https://example.invalid/p7f]])
        变量 结果 : 网络请求结果 = 网络请求.取网络请求结果()
        盒.网络文本 = 结果.到文本()
        变量 判定任务 : 任务<空> = 盒.判定(分数)
        网络请求.结束网络请求()
    结束 事件
结束 类
