# S44pkg 打包（Windows Development） 完成报告

日期：2026-11-22　范围：把当前工作区（S44 开始界面 + S43 场景清理 + S42 种子世界 + 更早内容）打成可分发的 Windows Development 包，并在包内做启动/自检验证。

## 0. 结论

- 新增可复用打包脚本 `Tools/make-package.ps1`（S43 删掉旧 `make-playtest-package.ps1` 后的替代版）：编译 `World Win64 Development` → `world.selfcheck` 8/8 预检 → `RunUAT BuildCookRun`（cook/stage/pak/archive）→ 补松文件 + 启动器 + 包说明。
- 产物：`dist\Windows\`（**3.1 GB**），入口 `dist\Windows\World.exe`，内容在 `dist\Windows\World\Content\Paks\`：
  - `World-Windows.ucas` 2,846,742,496 B、`World-Windows.utoc` 1,059,140 B、`World-Windows.pak` 11,478,652 B、`global.ucas/utoc`。
- cook：**1370 总数 / 1363 已 cook / 7 平台跳过**，0 cook 错误；stage 45.9 s，BuildCookRun 总计 65 s。
- 包内验证：启动图 `L_Boot` 正常；`Boot -> MainMenu reason=boot start screen`（开始界面在包里）；点「开始游戏」→ `[SEED] new world: seed=1563959121`；`world.selfcheck` **PASS (8/8)**。
- 上一版包（11-18）没有删除，挪到 `Saved\Backup\dist-windows-20261122-141051\`（3.0 GB，可回滚）。

## 1. 打包前必须修的两处问题

### 1.1 Game target 编不过（editor-only API）

`Build.bat World Win64 Development` 首次失败，4 处 `SetActorLabel`（编辑器专用 API，Game target 里不存在）：

- `FactoryConsoleCommands.cpp` 693 / 749 / 776（S37/S38 截图辅助，属既有代码，之前只编过 WorldEditor 所以没暴露）；
- `FactoryMenuWidget.cpp` 2468（S44 标题机位命名）。

修法：全部用 `#if WITH_EDITOR ... #endif` 包住。修后 `World` 与 `WorldEditor` 两个 target 均编译通过（0 error / 0 warning C）。

### 1.2 cook 收尾失败（GameFeatureData 资产规则）

cook 内容其实已全部写出（1370/1370），但 `UnrealEditor-Cmd` 以 `Failure - 2 error(s)`、ExitCode 1 退出，UAT 判 `Error_UnknownCookFailure`：

```
LogGameFeatures: Error: Asset manager settings do not include a rule for assets of type GameFeatureData...
LoadErrors: Error: 资产管理器设置不包含类型为GameFeatureData的资产条目...
```

来源：`.uproject` 启用的编辑器工具集插件（`AllToolsets` / `ModelContextProtocol` / `UnrealAgentLink`，均为 Editor 模块）会加载 GameFeatures，而工程没有声明扫描规则。修法：在 `Config/DefaultGame.ini` 补引擎推荐的默认规则（编辑器专用、不进包）：

```ini
[/Script/Engine.AssetManagerSettings]
+PrimaryAssetTypesToScan=(PrimaryAssetType="GameFeatureData",AssetBaseClass="/Script/GameFeatures.GameFeatureData",bHasBlueprintClasses=False,bIsEditorOnly=True,bOnlyCookProductionAssets=False,bShouldManagerDetermineTypeAndName=False,bShouldScanPrimaryAssetType=False,PrimaryAssetRules=(Priority=0,ChunkId=-1,bApplyRecursively=False,CookRule=Unknown))
```

补后 BuildCookRun `ExitCode=0 (Success)`，日志里那两条 Error 消失。

## 2. 脚本做了什么（`Tools/make-package.ps1`）

1. 把上一次 `dist\Windows` 挪到 `Saved\Backup\dist-windows-<时间戳>`（`-KeepOld` 可跳过）。
2. `Build.bat World Win64 Development -NoUBA`：本机 UAT 内的 UBA 会崩（10 GB pagefile），所以自己先编，UAT 只做 cook/stage。
3. 预检：`UnrealEditor-Cmd -game -nullrhi -nomenu -ExecCmds="world.selfcheck 1"`，不 PASS (8/8) 就拒绝 cook。
4. `RunUAT BuildCookRun -platform=Win64 -clientconfig=Development -cook -stage -pak -archive -archivedirectory=dist -map=/Game/Maps/L_Boot -nodebuginfo -nop4 -utf8output -unattended`（不带 `-build`）。
5. 补 3 个 C++ 按路径读的松文件清单：`Content/Realistic/{s28_realassets,s20_samples,s29_highpoly}.txt` → 包内 `World/Content/Realistic/`。
6. 写启动器与说明：`dist\Windows\开始游戏.bat`（开始界面）、`开始游戏-无菜单.bat`（`-nomenu` 直进）、`README-包说明.txt`。

用法：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\make-package.ps1
powershell ... -File Tools\make-package.ps1 -SkipBuild      # 已有 World.exe
powershell ... -File Tools\make-package.ps1 -SkipCook       # 只编译 + 预检
```

## 3. 验证

| # | 项目 | 结果 |
|---|---|---|
| 1 | `World` target 编译（Game） | **Succeeded**，0 error（`build/s44pkg/world-build2.log`） |
| 2 | `WorldEditor` target 编译 | **Succeeded**（`build/s44pkg/editor-build.log`） |
| 3 | 预检 `world.selfcheck`（打包前） | **PASS (8/8)**（`build/s44pkg/selfcheck.log`） |
| 4 | BuildCookRun | **BUILD SUCCESSFUL / ExitCode=0**，cook 1370 总数 1363 已 cook，65 s（`build/s44pkg/cook.log`） |
| 5 | 包布局 + 体积 | `dist\Windows\World.exe`，pak/IoStore 齐全，**3.1 GB** |
| 6 | 包内启动 + 开始界面截图 | `LoadMap /Game/Maps/L_Boot`；`Boot -> MainMenu reason=boot start screen`；`World/Saved/Screenshots/S44/S44_start.png`（`build/s44pkg/pkg-startshot.log`） |
| 7 | 包内点「开始游戏」 | `[SEED] new world: seed=1563959121`、`无存档 → 随机种子新世界`（`build/s44pkg/pkg-newgame.log`） |
| 8 | 包内 `world.selfcheck`（`-nomenu`） | **PASS (8/8)**（`build/s44pkg/pkg-selfcheck.log`） |

## 4. 已知限制

1. 开发工具链插件（`UnrealAgentLink` / `ModelContextProtocol` / `AllToolsets`）仍是 Editor 模块，不随包分发；但为了 cook 退出码为 0，工程里保留了上面那条 `GameFeatureData` 资产规则（规则本身 `bIsEditorOnly=True`，不影响包内容）。
2. Development 包保留 `world.*` 控制台命令与调试信息；如果要对外发布，改 `-clientconfig=Shipping`（脚本未做 Shipping 分支）。
3. 包内 `dist\Windows\World\Saved\` 是刚才验证跑出来的运行产物（截图/日志/GameUserSettings），分发前可删。
4. 旧包回滚点在 `Saved\Backup\dist-windows-20261122-141051\`（3.0 GB），确认新包没问题后可删掉省空间。
5. 本次未重打 Git（按用户选择「不提交，只打包」）；工作区仍有大量他人未提交改动。
6. 打包脚本只覆盖 Windows/Win64 + Development；Linux/Server 等平台未接入。

## 5. 文件清单

- 新增：`Tools/make-package.ps1`、本报告。
- 修改：`Config/DefaultGame.ini`（GameFeatureData 资产规则）、`Source/FactoryGame/Private/FactoryConsoleCommands.cpp`（3 处 `WITH_EDITOR` 守卫）、`Source/FactoryGame/Private/FactoryMenuWidget.cpp`（1 处 `WITH_EDITOR` 守卫）、`README.md`（打包章节）。
- 产物：`dist\Windows\`（3.1 GB，未入库）、`build/s44pkg/*.log`。
- 备份：`Saved\Backup\dist-windows-20261122-141051\`（旧包）。
