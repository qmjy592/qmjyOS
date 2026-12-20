# QBuild 2.0.0 完整升级与验收说明

## 目标
QBuild 2.0.0 保留 QBuild 1.0.0 项目管理能力和旧 CLI，并将默认内核构建流程升级为并行 DAG 引擎。QBuild 工具版本与 qmjyOS 系统版本独立。

## 功能
- 模块计划器导出 module/source/output/bits 结构化对象映射。
- 每个对象文件对应独立 DAG 节点，最终 BIOS/UEFI 链接任务依赖所有对象任务。
- 拒绝重复任务 ID、未知依赖、重复产物和循环依赖。
- 并行任务调度，jobs 参数限制并发数。
- SHA-256 缓存键包含命令、工作目录、环境、编译器版本、显式输入和 depfile 头文件。
- 首次构建完成后重新计算缓存键，把刚生成的 depfile 纳入缓存，避免第二次构建额外全量重编译。
- 缓存命中前检查输出路径、大小和 SHA-256；输入变化、输出缺失或篡改会触发重建。
- 构建失败时将最新产物清单标记 failed，verify 不会误用上次成功的旧清单。
- qbuild build 默认 DAG；--engine make 保留旧路径；--force 禁用缓存。
- BIOS 和 UEFI 使用独立最终链接任务；UEFI 不编译 BIOS 32 位对象。
- 保留配置、模块启停、快照恢复、测试、报告、doctor 和 clean 命令。

## 命令
    ./qbuild build --arch x86_64 --boot bios --jobs 2
    ./qbuild build --arch x86_64 --boot uefi --jobs 2
    ./qbuild build --module FS_VFS --arch x86_64 --boot bios
    ./qbuild build --force --jobs 2
    ./qbuild build --engine make --jobs 2
    ./qbuild verify
    ./qbuild test --arch x86_64 --boot bios --jobs 2
    ./qbuild test --arch x86_64 --boot uefi --jobs 2

## 测试门槛
自动化测试覆盖 DAG 图验证、循环/未知依赖、重复输出、依赖顺序、缓存命中、输入变化、force、depfile 续行和空格转义、失败报告、产物篡改检测。仓库集成测试必须验证 BIOS 完整构建和 QEMU、UEFI 构建和 OVMF、二次构建缓存命中、输入变化只使相关任务失效、verify 检测篡改、旧 Make 路径兼容。全部 GitHub Actions 完成前不得标记正式验收。

## 验收边界
静态检查和 Host 单元测试不等于固件运行测试。若 BIOS QEMU 或 UEFI OVMF 尚未运行或失败，必须明确标记未验收，不得只凭编译通过宣布 QBuild 2.0.0 完成。
