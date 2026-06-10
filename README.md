# 工厂工具管理信息系统

面向《程序设计课程实践》项目 1 的完整 C11 桌面程序。系统使用 Win32
Unicode GUI、Common Controls、GDI 和链表实现，不依赖 Python、EasyX 或
第三方运行库。

## 运行

直接运行 `release/工厂工具管理系统.exe` 或 `release/FactoryToolManager.exe`。

- 支持 Windows 10/11 64 位。
- 默认管理员：`admin` / `admin123`。
- 首次登录可选择生成演示数据或进入空白系统。
- 演示数据会额外创建操作员：`operator` / `operator123`。
- 程序从可执行文件所在目录创建 `data`、`logs` 和 `exports`，因此整个
  `release` 文件夹可直接复制到 U 盘，不受盘符变化影响。
- 首次使用后请在“用户与权限”页面修改默认密码。

## 功能

- 工具增删改查、精准/模糊组合查询、历史关联工具安全归档。
- 借用、部分归还、损坏归还、逾期识别和库存联动。
- 管理员与操作员权限、PBKDF2-SHA256 密码、审计日志。
- 总资产、库存、低库存、逾期和借用排行图形化仪表盘。
- 工具、借还记录与统计结果导出 UTF-8 CSV。
- CRC32 数据校验、临时文件原子替换和自动备份恢复。
- 纯 C MLP 需求预测，以及样本不足时的加权移动平均回退。

## 智能预测

模型结构为 `6 -> 12 -> 6 -> 1`，输入最近六周需求，输出下一周需求。
系统从借还记录生成时间序列，按时间顺序划分 80% 训练集和 20% 验证集。

训练实现包括：

- He 初始化与 ReLU；
- 均方误差和 L2 正则；
- 动量 SGD、批量大小 16；
- 全局梯度范数裁剪；
- 验证集早停；
- 中心差分数值梯度检查，相对误差必须小于 `1e-3`。

单个工具少于 30 个可训练窗口时，不强行训练神经网络，而是明确提示并使用
越近期权重越高的移动平均预测。演示数据已包含足以训练的历史跨度。

## 构建与测试

安装 MinGW-w64 GCC 后双击或在终端运行：

```bat
build_portable.bat
```

脚本使用相对路径，能避开部分 Make 工具对中文绝对路径兼容不佳的问题。
它会静态构建程序、构建测试并运行全部测试。也可以在不含中文的目录使用：

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

自动测试覆盖日期校验、权限、工具编号唯一性、库存不足、部分/损坏归还、
重复归还、统计、CSV、持久化、自增编号、CRC 损坏恢复、预测回退、MLP
训练和梯度检查。

## 目录

```text
include/tms.h       公共结构和服务接口
src/core.c          业务、认证、存储、审计和导出
src/mlp.c           MLP、训练、梯度检查和预测
src/gui.c           Win32 界面与 GDI 图表
tests/test_core.c   自动测试
resources/          Windows 清单
release/            U 盘交付目录
```
