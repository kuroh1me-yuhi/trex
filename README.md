# World

Unreal Engine 5.8.4 项目。这个仓库里放的是**源码与文档**，打包好的可玩版本在 Releases。

## 怎么打开

### A. 直接玩（不用装 UE）

1. 到 [Releases](https://github.com/kuroh1me-yuhi/trex/releases/tag/v0.0.1) 下载全部 4 个分卷：
   `world-win64-5.8.4.7z.001`、`.002`、`.003`、`.004`
2. 四个文件放**同一个文件夹**里（少一个都解不开）
3. 用 7-Zip 右键 `.001` → 提取到当前文件夹
4. 双击解出来的 `Windows\World.exe` 开始游戏

### B. 打开工程（UE 5.8.4）

1. `git clone https://github.com/kuroh1me-yuhi/trex.git`
2. 把打包用的 `Content/`、`Plugins/` 放回仓库根目录（体积太大，未入库）
3. 右键 `World.uproject` → **Generate Visual Studio project files**
4. 双击 `World.uproject` 打开编辑器，点 **Play** 试玩

> 双击 `.uproject` 打开的是**编辑器**，不是游戏；想直接玩走 A。
