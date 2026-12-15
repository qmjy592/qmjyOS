# QBuild 2.0.0 更新包（开发中）

## 本次新增

- `tools/qbuild/build_engine.py`：并行任务 DAG 执行引擎。
- 基于任务输入、编译器版本、命令参数和 depfile 依赖的 SHA-256 缓存。
- 构建任务输出检查。
- 构建产物 SHA-256 清单。
- `verify` 产物完整性验证。
- 独立入口 `tools/qbuild/qbuild2`。

## 使用

```sh
./tools/qbuild/qbuild2 build --manifest build/tasks.json --jobs 2
./tools/qbuild/qbuild2 build --manifest build/tasks.json --jobs 2 --force
./tools/qbuild/qbuild2 verify
任务清单使用 JSON。每个任务包含唯一 id、command、outputs，可选 deps、
inputs、cwd、environment 和 depfile。
兼容边界
本版本先以独立引擎接入，不替换旧 qbuild 命令。
Makefile 仍负责最终链接、BIOS/UEFI 镜像生成和既有内核测试。
模块计划器到对象任务清单的自动转换、完整测试统一报告和旧 CLI 集成
尚未完成，不得将本开发包标记为正式验收版。
缓存注意事项
使用 Clang/GCC 编译时建议启用 -MMD -MF <depfile>，
并在任务中填写对应 depfile，以纳入头文件依赖。
