包名 示例.指代标量接收者
// P6 第五段：JVM_基本类型 进程序后，文本/整数 是
// @指代类("String"/"int") proxy 类，其实例方法 this 是
// ptr，但接收者值是内建标量（文本串指针/整数 i32），
// 如 安卓_颜色操作 颜色.到大写()、A值.到十六进制()。
// 段前两类未进程序、调用走 unresolved 占位；现解析到
// 真方法，接收者 cast 到 ptr 进占位调用并记 note，
// P7 内联时 #this 按标量类型用。旧二进制本夹具
// build 链接期 argument type mismatch。
@指代类("String")
类 文本
    方法 到大写() : 文本
        code return #this.toUpperCase();
    结束 方法

    属性读 长度() : 整数
        code return #this.length();
    结束 属性
结束 类

@指代类("int")
类 整数
    方法 到十六进制() : 文本
        code return Integer.toHexString(#this);
    结束 方法
结束 类

@指代类("double")
类 小数
    方法 到整数() : 整数
        code return (int) #this;
    结束 方法
结束 类

类 指代标量检查
    @静态
    方法 用文本(颜色 : 文本) : 文本
        返回 颜色.到大写()
    结束 方法

    @静态
    方法 用长度(颜色 : 文本) : 整数
        返回 颜色.长度
    结束 方法

    方法 用整数(值 : 整数) : 文本
        返回 值.到十六进制()
    结束 方法

    方法 用小数(值 : 小数) : 整数
        返回 值.到整数()
    结束 方法
结束 类
