// world - S5 UE 接入：模拟运行时（引擎无关的适配层本体）。
//
// FSimRuntime 是「S3 模拟核心 + S2 地形 + S4 存档」在游戏侧的持有者：
//   - 持有 World::Sim::SimWorld（10 Hz 定步长）与 WorldGen::TerrainGenerator；
//   - 命令队列：游戏层随时 Enqueue，固定步开头由 SimWorld 按序执行；
//   - PumpMilliseconds：把帧时间喂给 SimWorld 的整数微秒累加器，一步 100 ms，
//     每帧最多补 3 步（S3 已实现，这里只做边界裁剪）；
//   - SaveToFile / LoadFromFile：包一层 S4 的 SaveWriter / SaveReader；
//   - SpawnTestLayout：S5 验收用的「100 台机器」测试布局。
//
// 本类刻意不是 UObject：游戏、PIE、编辑器、无头 commandlet 都能直接跑，
// 也让 S6 性能门可以在没有渲染的情况下压测同一个运行时。
#pragma once

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace World::Save
{
struct SaveGame;
} // namespace World::Save

namespace World::Game
{

/// 一块地 = 1 m = 100 uu。S3 的坐标单位是「地块」，UE 用厘米。
inline constexpr std::int32_t TileSizeCm = 100;

/// 玩家状态在游戏层的容器（与 S4 Save::PlayerSave 字段一一对应）。
/// 这里不直接 include FactorySave，避免运行时头文件拖进存档实现；
/// SimRuntime.cpp 里用 static_assert 保证两者布局一致。
struct FPlayerSnapshot
{
    static constexpr int MaxSlots = 18;

    std::int32_t TileX = 0;
    std::int32_t TileY = 0;
    std::uint16_t SubTileXMilli = 0; // 0..999
    std::uint16_t SubTileYMilli = 0; // 0..999
    std::uint16_t YawDegrees = 0;    // 0..359
    std::uint8_t Health = 1;
    std::uint8_t MaxHealth = 1;
    std::uint8_t Power = 100;
    std::uint8_t SlotCount = 0;
    std::array<Sim::ItemStack, MaxSlots> Slots{};
};

/// HUD 每帧要显示的东西（纯数据，方便无头验证）。
struct FHudState
{
    std::uint64_t Tick = 0;
    int Machines = 0;
    int Belts = 0; // S13.3 起只统计遗留传送带（旧存档）
    int BeltItems = 0;
    int Pipes = 0;     // S13.3：管道节点数
    int PipeItems = 0; // S13.3：管内整数流量件数（不逐件渲染）
    int PowerSupplyPercent = 100;
    int PowerGenerationKw = 0;
    int PowerLoadKw = 0;
    int Health = 1;
    int MaxHealth = 1;
    /// 快捷栏 9 格 + 第 10 格保留给 S5 的兼容检查（S7 只显示前 9 格）。
    std::array<std::string, 10> Hotbar{};
    /// S7 背包 9 格（槽位 9..17）。
    std::array<std::string, 9> Backpack{};
    int HotbarSlots = 10;
    int SelectedHotbarSlot = 0;
};

class FSimRuntime
{
public:
    /// 测试布局的结果，用于日志/验收。
    struct FSpawnReport
    {
        int Requested = 0;
        int MachinesBuilt = 0;
        int BeltsBuilt = 0;
        int Rejected = 0;
        std::int32_t OriginX = 0;
        std::int32_t OriginY = 0;
    };

    struct FMetrics
    {
        std::uint64_t TotalSteps = 0;
        double TotalStepMs = 0.0;
        double SimMsPerStep = 0.0;
        double LastPumpMs = 0.0;
        int LastPumpSteps = 0;
        int PeakStepsPerPump = 0;
        std::uint64_t Pumps = 0;
    };

    FSimRuntime();
    ~FSimRuntime();

    FSimRuntime(const FSimRuntime&) = delete;
    FSimRuntime& operator=(const FSimRuntime&) = delete;

    // ---- 生命周期 ---------------------------------------------------------

    /// 建立世界与地形；重复调用等价于 Reset。
    void Initialize(std::uint32_t InSeed);
    void Shutdown();
    bool IsInitialized() const noexcept { return bInitialized; }

    /// 世界实例序号：每次 Initialize/LoadFromFile 都 +1。
    /// 表现层用它发现「tick 可能倒退/归零」的世界重建（压测 reset、读档），
    /// 从而强制重同步，而不是只比 Tick。
    std::uint32_t GetWorldSerial() const noexcept { return WorldSerial; }

    // ---- 命令 -------------------------------------------------------------

    void Enqueue(const Sim::SimCommand& Command);
    void Enqueue(std::span<const Sim::SimCommand> Commands);
    std::size_t PendingCommandCount() const noexcept { return World.PendingCommandCount(); }
    const std::vector<Sim::CommandResult>& LastCommandResults() const noexcept
    {
        return World.LastCommandResults();
    }

    // ---- 时间推进 ---------------------------------------------------------

    /// 帧时间 → 固定步。返回本帧实际执行的步数（0..3）。
    int PumpMilliseconds(std::int64_t DeltaMilliseconds);
    /// 直接跑 Count 个固定步（自测/压测用，不走累加器）。
    int StepFixed(int Count);
    /// 见 SimWorld::AdvanceMilliseconds（自测用）。
    int AdvanceMilliseconds(std::int64_t DeltaMilliseconds);

    /// S8：每个固定步之后调用（参数 = 本次推进的步数）。
    /// 战斗/电量生存等「游戏层每 tick 逻辑」挂在这里，保证玩家 Tick、建造命令、
    /// 读档后的补步都走同一条 10 Hz 路径；不参与 S3 的校验和/存档。
    using FPostStepHook = std::function<void(int)>;
    void SetPostStepHook(FPostStepHook Hook);

    // ---- 世界与快照 -------------------------------------------------------

    const Sim::SimWorld& GetWorld() const noexcept { return World; }
    Sim::SimWorld& GetWorld() noexcept { return World; }
    Sim::WorldSnapshot BuildSnapshot() const { return World.BuildSnapshot(); }
    std::uint64_t Checksum() const { return World.Checksum(); }
    std::uint32_t GetSeed() const noexcept { return Seed; }

    // ---- 地形（S2） -------------------------------------------------------

    const WorldGen::TerrainGenerator& GetTerrain() const;
    /// C2：可写地形（放置机器时把足迹压平，写进 TerrainEditStore 覆盖层）。
    /// 未初始化时返回一个进程内静态生成器（写入会被丢弃，调用方无需判空）。
    WorldGen::TerrainGenerator& GetTerrainMutable();
    /// 全局地块的地面高度（厘米 == UE 单位 uu）。越界/未初始化返回 0。
    std::int32_t GroundHeightCm(std::int32_t TileX, std::int32_t TileY) const;

    // ---- 存档（S4） -------------------------------------------------------

    /// 路径是 UTF-8 字符串；父目录会自动创建。
    bool SaveToFile(const std::string& AbsolutePath, std::string* OutError = nullptr);
    bool LoadFromFile(const std::string& AbsolutePath, std::string* OutError = nullptr);

    /**
     * S14：只组装 SaveGame、不碰文件系统（自动存档后台线程写盘用）。
     * 必须在游戏线程调用（会读 SimWorld 快照 / 玩家状态）；返回的对象是纯值数据，
     * 之后可以安全地 move 到后台线程交给 SaveWriter::WriteFile。
     */
    bool BuildSaveGame(const std::string& SaveName, World::Save::SaveGame& OutGame,
                       std::string* OutError = nullptr);

    /// 最近一次读档的来源（0 = 主文件，1..3 = bak1..bak3，-1 = 未读过）。
    int LastLoadBackupIndex() const noexcept { return LastBackupIndex; }

    // ---- 玩家状态（S5 占位，S7 接管背包/建造） ----------------------------

    FPlayerSnapshot& GetPlayer() noexcept { return Player; }
    const FPlayerSnapshot& GetPlayer() const noexcept { return Player; }

    /** S7 背包（18 格：快捷栏 9 + 背包 9）。它是玩家物品的唯一权威。 */
    FInventory& GetInventory() noexcept { return Inventory; }
    const FInventory& GetInventory() const noexcept { return Inventory; }

    /**
     * 把背包紧凑写进 FPlayerSnapshot（S4 的 PlayerSave 要求 SlotCount 内每格都有效）。
     * 写存档前调用；S5 的自测直接改 Player，不经过这里，所以旧路径不受影响。
     */
    void SyncPlayerFromInventory();
    /** 读档后把 Player.Slots 的前 SlotCount 格放回背包（空格补 InvalidId）。 */
    void AdoptInventoryFromPlayer();

    // ---- S5 测试内容 ------------------------------------------------------

    /// 以 Origin 为左下角铺一个 spacing 格的网格，摆放 Count 台机器 + 一条传送带。
    /// 命令入队后立即跑一步并统计成功数。
    FSpawnReport SpawnTestLayout(int MachineCount, std::int32_t OriginX = 0,
                                 std::int32_t OriginY = 0, std::int32_t Spacing = 4);

    // ---- HUD / 指标 -------------------------------------------------------

    FHudState BuildHudState() const;
    const FMetrics& GetMetrics() const noexcept { return Metrics; }

private:
    void RecordPump(double ElapsedMs, int Steps);

    Sim::SimWorld World;
    std::optional<WorldGen::TerrainGenerator> Terrain;
    FPlayerSnapshot Player;
    FInventory Inventory;
    FPostStepHook PostStepHook;
    std::uint32_t Seed = 1;
    std::uint32_t WorldSerial = 0;
    bool bInitialized = false;
    int LastBackupIndex = -1;
    FMetrics Metrics;
};

} // namespace World::Game
