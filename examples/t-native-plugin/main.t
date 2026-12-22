包名 结绳.原生插件示例

// .t 原生插件示例（2026-12-22）：作者零 C 概念。类名固定
// 原生插件，@静态 方法 调用(操作, 参数) 收发 JSON 文本；
// 编译器 --native-plugin example.t-native-hello 合成契约三
// 符号（query/call/set_host）与 C 字符串衔接，宿主回调走
// 原生宿主.调用，抛错走 原生宿主.抛出异常 后立即返回。
//
// 构建（绳包带 JSON 与 Linux 基本库子集，gc 按契约符号裁剪）：
//   aster build-t --so --soname plugin.so \
//       --native-plugin example.t-native-hello \
//       --rope examples/t-native-plugin/rope \
//       --rope stdlib-t-linux \
//       examples/t-native-plugin/main.t -o plugin.so
//
// 行为：menu_action 解析参数 JSON、回调宿主 host.ping、
// 返回 {"message": ...}；explode 演示异常转非零返回；
// 未知操作抛错（契约要求未知 op 必须失败）。

类 原生插件
    // 可选：缺省用 --native-plugin 的 id；写了则以此为准，
    // 须与插件清单 id 一致，否则宿主拒绝加载。
    @静态
    方法 标识() : 文本
        返回 [[example.t-native-hello]]
    结束 方法

    @静态
    方法 调用(操作 : 文本, 参数 : 文本) : 文本
        如果 操作 == [[menu_action]] 则
            变量 入参 : JSON对象 = JSON对象.解析(参数)
            如果 入参.是否有效() == 假 则
                原生宿主.抛出异常([[参数 JSON 无效：]] + 入参.取错误())
                返回 [[{}]]
            结束 如果
            变量 选中 : 文本 = 入参.取文本([[selected_text]], [[（无选中文本）]])
            // 宿主回调：未 set_host 或宿主返回非零时抛 .t 异常，
            // shim 转为非零返回 + 错误文本，作者无需判空指针。
            变量 宿主回 : 文本 = 原生宿主.调用([[host.ping]], [[{"from":"example.t-native-hello"}]])
            变量 宿主对象 : JSON对象 = JSON对象.解析(宿主回)
            变量 宿主消息 : 文本 = 宿主对象.取文本([[message]], [[（宿主无消息）]])
            变量 结果 : JSON对象 = 创建 JSON对象
            结果.置入文本([[message]], [[你好，原生插件！选中：]] + 选中 + [[；宿主：]] + 宿主消息)
            结果.置入整数([[selected_length]], Linux文本长度(选中))
            返回 结果.到文本()
        结束 如果
        如果 操作 == [[host_fail]] 则
            // 宿主返回非零：原生宿主.调用 抛 .t 异常带宿主文案，
            // shim 转非零返回，作者无需判返回码。
            变量 回 : 文本 = 原生宿主.调用([[host.no_such]], [[{}]])
            返回 回
        结束 如果
        如果 操作 == [[explode]] 则
            原生宿主.抛出异常([[示例插件主动失败（explode）]])
            返回 [[{}]]
        结束 如果
        原生宿主.抛出异常([[未知操作：]] + 操作)
        返回 [[{}]]
    结束 方法
结束 类
