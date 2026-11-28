# 核心测试状态（2026-11-28 快照）

本文件由快照构建时的实测结果生成，随源码一起公开，用于说明 CI 的失败项从哪来。

## 环境与命令

- 编译器：MinGW-W64 g++ 16.2.0（ucrt，C++20），CMake 4.4.4，Ninja，Release。
- 命令：`cmake -S Tools/simtests -B build/simtests -G Ninja -DCMAKE_BUILD_TYPE=Release` → `cmake --build` → `ctest --output-on-failure`。
- 结果：**232 项断言集合中 224 通过、8 未过**；整套耗时约 1575 s（工程注释预估 20–25 分钟，主要花在默认侵蚀地形按 1024² 宏块的生成上）。

## 未通过的 8 项

| 用例 | 断言位置 | 实测 | 用例目标 |
|---|---|---|---|
| `world.s49_lowland_is_flat` | `Tools/simtests/tests/world_s49_test.cpp:379` | 低地平坦率 20.8% | ≥ 30% |
| `world.s49b_flat_and_slope` | `Tools/simtests/tests/world_s49b_test.cpp:528` | 平坦率 18.6% | ≥ 20% |
| `world.s49c_flat_band` | `Tools/simtests/tests/world_s49c_test.cpp:365` | 平坦率 20.8% | ≥ 30% |
| `world.s49c_zero_step_in_band` | `Tools/simtests/tests/world_s49c_test.cpp:328` | 零步进比例 5.6% | ≥ 6%（文档目标 8–15%） |
| `world.s49d_slope_continuous` | `Tools/simtests/tests/world_s49d_test.cpp:392` | 平坦率 18.1% | ≥ 45%（文档目标 50–70%） |
| `world.archetype_distribution` | `Tools/simtests/tests/world_s21_test.cpp:166` | 海洋原型↔群系一致率 61%（198104/270448 格），海洋占比 7.32% | ≥ 65% |
| `s8.combat_patrol_chase` | `Tools/simtests/tests/s8_test.cpp:399` | 追击后生命值未等于 3 | `GetHealth() == 3` |
| `s8.player_survival` | `Tools/simtests/tests/s8_test.cpp:586,588` | 护盾电量与回复事件均为 0 | `GetPower() > 0`、`GetRechargeEvents() > 0` |

## 说明

- 前 6 项是**地形数值契约与当前默认地形不匹配**：S49/S49b/S49c/S49d 阶段把平坦率等指标按当时的地形版本钉死；`game/阶段/Z1 塞尔达式世界生成 完成报告.md` 的「剩余工作」表已把这类用例列为“旧形体契约（v8 时代量纲）”，计划按新的地形量纲重钉阈值，尚未执行。
- `s8` 两项是生存/战斗数值在调中的断言，与被排除的 `Content/` 资产无关（这些用例是纯 C++ 模型层）。
- 以上 8 项**不影响编译**：同一快照 `cmake --build` 85 个目标全部成功；`Tools/validate_data.py --check`（CI 的数据表校验步骤）预期通过，因为 `Data/` 与生成头 `Source/FactorySim/Core/Generated/DataTables.h` 是同一次导出。
