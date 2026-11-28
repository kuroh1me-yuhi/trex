# world

大型自动化工厂游戏（UE 5.8.4，Windows 单机，GitHub Releases 分发）。

本仓库 = **工程骨架 + 设计与阶段文档**：`game/` 是 Obsidian 文档库，其余是 UE 工程与引擎无关的工具链。
当前进度：**S8 P1 内容闭环已完成**（S0–S8；S43 起演示与自测入口已删，新世界只剩种子随机 Clean 世界；S44 起开机先进开始界面（标题页），点「开始游戏」即有存档载入最新存档、无存档用随机种子新建（界面不显示种子，`-worldseed=` 可钉死），`-nomenu` 直进游戏）。

> **GitHub 快照（2026-11-28）**：本仓库只收录源码、配置、数据与文档（约 16 MB），
> `Content/` `Plugins/` `Art/` 与打包产物不入库——补齐方式见下方「仓库范围」。

## 仓库范围

| | 内容 |
|---|---|
| **入库** | `Source/`（7 个 C++ 模块）、`Config/`、`Data/`、`Tools/`（工具链与单测）、`scripts/`、`docs/`、`game/`（Markdown 文档）、`.github/workflows/` |
| **不入库** | `Content/`、`Plugins/`、`Art/`、`ArtStaging/`（数 GB 的 UE 资源、第三方插件与美术源文件） |
| **不入库** | `Binaries/`、`Intermediate/`、`Saved/`、`DerivedDataCache/`、`build/`、`dist/`（引擎生成物与打包产物） |

补齐可运行工程：

1. `git clone` 本仓库到本地工程目录（目录名随意，下称 `<repo>`）。
2. 从项目的 Releases / 内部资产库取回 `Content/`、`Plugins/`，放到与 `World.uproject` 同级的位置。
3. `Plugins/` 需包含 `World.uproject` 声明的第三方插件（`UnrealAgentLink`、`ModelContextProtocol` 等）；`PCG`、`Volumetrics`、`PythonScriptPlugin`、`EditorScriptingUtilities`、`AllToolsets` 随 UE 5.8.4 提供。

> 仓库内部分工具脚本保留了开发机历史路径（如 `E:\gameset\...`），在别的机器上运行前按 `<repo>` 实际路径改写即可。

## 快速开始（不需要 UE）

```bash
git clone <this-repo> world && cd world

# 1) 引擎无关的核心 C++ 单测（CMake + Ninja + g++/MSVC）
cmake -S Tools/simtests -B build/simtests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/simtests
ctest --test-dir build/simtests --output-on-failure

# 2) 数据表与生成头一致性（CI 同款）
python Tools/validate_data.py --check
python Tools/gen_data_header.py --check
```

## 目录

| 路径 | 内容 |
|---|---|
| `World.uproject` | UE 工程入口（引擎 5.8，模块清单） |
| `Source/` | 7 个模块：`WorldCore` / `FactorySim` / `FactoryGame` / `FactoryUI` / `FactoryAudio` / `FactorySave` / `FactoryTools` |
| `Source/*/Core/` | **引擎无关的纯 C++ 核心**（S2–S8 的模拟/建造/科技/战斗核心），CMake 只编这一层 |
| `Tools/simtests/` | 核心的 CMake 工程、极简测试框架与用例 |
| `Tools/env-check.ps1` | 本机环境自检 |
| `Data/` | 物品 / 配方 / 机器 / 科技数据（S1） |
| `Config/` | UE 配置（`Content/` `Plugins/` 不入库，见「仓库范围」） |
| `.github/workflows/` | CI 骨架（只跑引擎无关的测试） |
| `docs/` | 技术手册与教程（TA / 渲染 / 动画） |
| `game/` | 设计文档、环境清单、阶段报告 |
| `docs/HISTORY.md` | 历史提交摘要（S0–S44，144 次提交） |

## 环境要求

- **S0–S4（不需要 UE）**：git、CMake ≥ 3.25、Ninja、MinGW g++（本机 16.2，C++20）、Python 3.12。
- **S5 起**：UE 5.8.4 + Visual Studio 2022（“使用 C++ 的游戏开发”工作负载）。步骤见 [环境安装清单](game/环境安装清单.md)。
- 自检：

```powershell
pwsh -NoProfile -File Tools/env-check.ps1          # S0–S4 缺工具才返回 1
pwsh -NoProfile -File Tools/env-check.ps1 -Strict  # 引擎 / VS 缺也返回 1
```

> 没有 PowerShell 7（`pwsh`），或提示「禁止运行脚本」时，用 Windows PowerShell 并跳过执行策略：
> `powershell -NoProfile -ExecutionPolicy Bypass -File Tools/env-check.ps1`

## 跑测试

```powershell
cmake -S Tools/simtests -B build/simtests -G Ninja
cmake --build build/simtests
ctest --test-dir build/simtests --output-on-failure
```

基准入口（S2 起用，S0 只有一个占位基准）：

```powershell
.\build\simtests\core_tests.exe --list
.\build\simtests\core_tests.exe --bench smoke
.\build\simtests\core_tests.exe --bench world   # S2 起才有
```

新增测试：在 `Tools/simtests/tests/` 放一个 `.cpp`，用 `TEST("名字") { ... }` 注册即可，CMake 用 `CONFIGURE_DEPENDS` 自动收集。

```cpp
#include "TestMain.h"

TEST("example.something")
{
    CHECK(1 + 1 == 2);
    CHECK_EQ(Sum({1, 2, 3}), 6);
    REQUIRE(ptr != nullptr);
}
```

### 测试状态（2026-11-28 快照）

本快照的引擎无关单测：**232 项中 224 通过、8 项未过**（MinGW g++ 16.2 Release，整套约 26 分钟）。
未过的 8 项全部是**阈值已在调、用例尚未重钉**的地形/生存数值契约，不影响编译：

- `world.s49_lowland_is_flat`、`world.s49b_flat_and_slope`、`world.s49c_flat_band`、`world.s49c_zero_step_in_band`、`world.s49d_slope_continuous`：平坦率 / 零步进比例低于用例目标（实测约 18–21%，目标 20–45%）；
- `world.archetype_distribution`：海洋原型与群系一致率 61%，低于用例要求的 65%；
- `s8.combat_patrol_chase`、`s8.player_survival`：生命 / 护盾回复数值断言未过。

逐项实测值与断言位置见 [docs/TEST_STATUS.md](docs/TEST_STATUS.md)。CI 的 `checks` 工作流会因此显示失败，属本次快照的已知状态。

## 打开工程（S5 起）

1. 确认 UE 5.8.4 已安装，并按「仓库范围」补齐 `Content/`、`Plugins/`。
2. 右键 `World.uproject` → *Generate Visual Studio project files*。
3. 双击 `World.uproject` 打开编辑器；或在 VS 里编译 `WorldEditor` 目标。

> **当前状态（S8）**：7 个模块已在 UE 5.8.4 编译通过；（S43 起 -run=*SelfTest 与 world.p1demo 已删除，见 game/阶段/S43 删除试玩场景 完成报告.md。）详见 `game/阶段/S8 完成报告.md`。

## 打包（Windows Development）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/make-package.ps1
```

- 流程：编 `World Win64 Development`（`-NoUBA`；本机 UAT 里 UBA 会挂）→ `world.selfcheck` 8/8 预检 → `RunUAT BuildCookRun`（cook/stage/pak/archive）→ 补松文件 + 启动器 + 包说明。
- 产物：`dist\Windows\World.exe` + `dist\Windows\World\Content\Paks\`（约 3.1 GB）。`开始游戏.bat` 进开始界面，`开始游戏-无菜单.bat` 直进游戏。
- 旧包不删，挪到 `Saved\Backup\dist-windows-<时间戳>\`；`-SkipBuild` / `-SkipCook` / `-KeepOld` 见脚本头注释。

## 设计约束（摘自 game/11、game/12）

- 模拟与渲染分离：机器不是 Actor、不每帧 Tick；核心只吃「命令」、出「快照」。
- `Source/*/Core/` 里禁止 include 任何 UE 头文件，用 CMake 单测覆盖。
- 模拟 10 Hz 定步长；数量用整数；传送带进度 0–1000 定点。
- 存档只存区块差分；`AUR1` + CRC32 + 三份备份。

## 文档

- 分阶段计划与验收命令：[game/12 分阶段执行计划.md](game/12%20分阶段执行计划.md)
- 技术方案：[game/11 实现方案.md](game/11%20实现方案.md)
- 环境安装：[game/环境安装清单.md](game/环境安装清单.md)
- 阶段报告：`game/阶段/`
- 快照测试状态：[docs/TEST_STATUS.md](docs/TEST_STATUS.md)
- 历史提交摘要：[docs/HISTORY.md](docs/HISTORY.md)

## 许可

本仓库尚未添加 `LICENSE`，默认保留所有权利。
