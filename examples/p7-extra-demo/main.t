// P7g 演示：extra_java 真调用 + 依赖库真打包真用 +
// 等待池化/异常消息。
//   extra: GridSpaceItemDecoration(17,false)（extra_java
//   源码经 Java 前端编进 DEX）mSpacing=17、
//   setStartFrom(3) 返回自身、mIncludeEdge=false。
//   dep: androidx.collection.ArrayMap（依赖库 jar 经自写
//   D8 默认真打包）put 20+22、size=2，和=42。
//   等待: 同步计算(41) 在 await 池工作线程执行（顺序码
//   1234、工作线程标记=0、恢复标记=1、结果 42）；
//   同步抛错失败码 -15 且错误信息带
//   java.lang.RuntimeException: p7g-probe。
// 全部真值吻合才显示 TD-P7G PASS（带实际值），FAIL 带
// 全部实际值。探针（运行Peer自检）先跑且不污染：异步
// 方法不转发、同步计算 dummy 小参数直接返回、无条件
// 抛错叶子只登记不调用；顺序码在自检后清零。判定在
// 异步方法内延迟后做，显示走 Activity 全局引用
// （P7e 教训）。
包名 示例.P7扩展演示

@外部依赖库("../../依赖库/androidx/collection-1.1.0.jar")
@外部依赖库("../../依赖库/androidx/annotation-1.3.0.jar")
@外部依赖库("../../依赖库/androidx/recyclerview-1.2.1.aar")
@外部依赖库("../../依赖库/androidx/core-1.6.0.aar")
@外部Java文件("../../extra_java/RecyclerView/ItemDecoration/GridSpaceItemDecoration.java")
@导入Java("com.Meng.decoration.GridSpaceItemDecoration")
@导入Java("androidx.collection.ArrayMap")
类 扩展盒
    变量 顺序码 : 整数
    变量 放行标志 : 整数
    变量 工作线程标记 : 整数
    变量 恢复线程标记 : 整数
    变量 结果值 : 整数
    变量 失败任务 : 任务<整数>

    方法 记录(数字 : 整数)
        顺序码 = 顺序码 * 10 + 数字
    结束 方法

    方法 是否主线程() : 整数
        code return Thread.currentThread() == android.os.Looper.getMainLooper().getThread() ? 1 : 0;
    结束 方法

    方法 扩展值() : 整数
        @code
        GridSpaceItemDecoration d = new GridSpaceItemDecoration(17, false);
        int v = d.setStartFrom(3).mSpacing;
        return v + (d.mIncludeEdge ? 100 : 0);
        @end
    结束 方法

    方法 依赖值() : 整数
        @code
        ArrayMap<String, Integer> map = new ArrayMap<>();
        map.put("a", 20);
        map.put("b", 22);
        return map.get("a") + map.get("b") + map.size() - 2;
        @end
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
        code throw new RuntimeException([[p7g-probe]]);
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
        变量 扩展 : 整数 = 扩展值()
        变量 依赖 : 整数 = 依赖值()
        变量 失败码 : 整数 = 失败任务.错误码
        变量 失败信息 : 文本 = 失败任务.错误信息
        如果 分数 > 0 且 扩展 == 17 且 依赖 == 42 且 顺序码 == 1234 且 结果值 == 42 且 工作线程标记 == 0 且 恢复线程标记 == 1 且 失败码 == -15 且 失败信息 == [[java.lang.RuntimeException: p7g-probe]] 则
            变量 通过行 : 文本 = [[TD-P7G PASS score=]] + 整数到文本(分数)
            通过行 = 通过行 + [[ extra=17 dep=42 order=1234 result=42 worker=0 resume=1 fail=-15 msg=]]
            通过行 = 通过行 + 失败信息
            显示问候(通过行)
        否则
            变量 失败行 : 文本 = [[TD-P7G FAIL score=]] + 整数到文本(分数)
            失败行 = 失败行 + [[ extra=]] + 整数到文本(扩展)
            失败行 = 失败行 + [[ dep=]] + 整数到文本(依赖)
            失败行 = 失败行 + [[ order=]] + 整数到文本(顺序码)
            失败行 = 失败行 + [[ result=]] + 整数到文本(结果值)
            失败行 = 失败行 + [[ worker=]] + 整数到文本(工作线程标记)
            失败行 = 失败行 + [[ resume=]] + 整数到文本(恢复线程标记)
            失败行 = 失败行 + [[ fail=]] + 整数到文本(失败码)
            失败行 = 失败行 + [[ msg=]] + 失败信息
            显示问候(失败行)
        结束 如果
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="P7g 扩展演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    变量 盒 : 扩展盒

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        盒 = 创建 扩展盒()
        盒.记录(1)
        变量 任务对象 : 任务<整数> = 盒.流程()
        盒.记录(2)
        盒.放行标志 = 1
        盒.失败任务 = 盒.失败流程()
        变量 判定任务 : 任务<空> = 盒.判定(分数)
    结束 事件
结束 类
