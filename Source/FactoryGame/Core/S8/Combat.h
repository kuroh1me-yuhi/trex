// world - S8 战斗与电量生存（引擎无关）。
//
// P1 只做「最小可玩」；S10.5 战斗方向降级（game/13 §2.2）：
//   - 玩家没有武器；战斗 = 自动防御（炮塔/围墙/供电），不做定时波次/Boss/多种敌人。
//   - 敌人只保留「拾荒者」1 类：在出生点附近巡逻；玩家进入 6 格仇恨半径后追击；
//     贴身每 2 s 攻击一次；血量 12、移动 0.9 格/秒。
//     敌人不是 Actor、不每帧 Tick：由 10 Hz 固定步驱动，位置用 1/1000 格整数表示。
//   - 低频环境威胁（-p1ref）：每 300 s 在玩家 12–20 格外刷 1 个拾荒者，全场同时存活 ≤ 2。
//   - 机枪塔：直接读 S3 的 Turret 机器（Data::MachineKind::Turret），
//     只有 `SupplyPercent > 0` 才开火；断电炮塔一枪不发（验收项）。
//   - 玩家电量生存（game/11 §6）：
//       电量 = 护盾；受击先扣护盾，护盾归零 → 减速 + 每秒掉血；
//       站在有电的电网节点（耗电机器/电线杆/在烧的发电机）附近可回充护盾。
//
// 敌人/炮塔状态不写进 S4 存档：读档后敌人清空、炮塔冷却归零（P1 接受；见 S8 报告）。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/SimWorld.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace World::Game
{

enum class EEnemyState : std::uint8_t
{
    Patrol = 0,
    Chase = 1,
    Attack = 2,
    Dead = 3,
};

struct FCombatEnemy
{
    std::int32_t Id = 0;
    std::int32_t XMilli = 0; // 1 格 = 1000
    std::int32_t YMilli = 0;
    std::int32_t HomeXMilli = 0;
    std::int32_t HomeYMilli = 0;
    std::int32_t PatrolTargetXMilli = 0;
    std::int32_t PatrolTargetYMilli = 0;
    std::int32_t FacingXMilli = 0;
    std::int32_t FacingYMilli = 0;
    std::int32_t Health = 12;
    std::int32_t MaxHealth = 12;
    EEnemyState State = EEnemyState::Patrol;
    std::int32_t AttackCooldown = 0;

    bool IsAlive() const noexcept
    {
        return State != EEnemyState::Dead && Health > 0;
    }
    int32_t TileX() const noexcept
    {
        return XMilli >= 0 ? XMilli / 1000 : -((-XMilli + 999) / 1000);
    }
    int32_t TileY() const noexcept
    {
        return YMilli >= 0 ? YMilli / 1000 : -((-YMilli + 999) / 1000);
    }
};

struct FCombatTurretState
{
    Sim::EntityId Id = Sim::InvalidEntityId;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    bool bPowered = false;
    std::uint8_t SupplyPercent = 0;
    std::int32_t Shots = 0;
    std::int32_t Kills = 0;
    std::int32_t RangeMilli = 0;
};

struct FSurvivalTickResult
{
    bool bShieldDropped = false;
    bool bHealthDrained = false;
    bool bRecharged = false;
    bool bDied = false;
    std::int32_t Power = 100;
    std::int32_t Health = 1;
};

/// 玩家电量 = 护盾 + 生存资源（S8 的新规则；S3 的电网是它的来源）。
class FPlayerSurvival
{
public:
    static constexpr std::int32_t MaxPower = 100;
    /// S52：生命上限改为 1（HUD 不再显示生命条）。
    static constexpr std::int32_t MaxHealth = 1;
    /// 一次敌人攻击扣多少护盾（4 下破盾）。
    static constexpr std::int32_t ShieldCostPerHit = 25;
    /// 护盾归零后每多少 tick 掉 1 点血（50 tick = 5 s）。
    static constexpr std::int32_t HealthDrainTicks = 50;
    /// 靠近有电电网时每多少 tick 回多少护盾。
    static constexpr std::int32_t RechargeTicks = 10;
    static constexpr std::int32_t RechargeAmount = 5;

    void Reset();
    /// 读档/存档桥接：S4 的 PlayerSave.Power / Health。
    void SetFromSaved(std::uint8_t InHealth, std::uint8_t InPower);

    /// 受到一次攻击：先扣护盾；护盾已空则扣血。返回是否刚刚破盾。
    bool ApplyHit(std::int32_t Damage);

    /// 每个固定步调用一次（10 Hz）。TileX/TileY 是玩家脚下地块。
    FSurvivalTickResult Tick(const Sim::SimWorld& World, std::int32_t TileX, std::int32_t TileY);

    std::int32_t GetPower() const noexcept
    {
        return Power;
    }
    std::int32_t GetHealth() const noexcept
    {
        return Health;
    }
    bool IsDead() const noexcept
    {
        return Health <= 0;
    }
    /// 护盾归零 → 减速（P1 规则：移动速度 ×0.5）。
    bool IsSlowed() const noexcept
    {
        return Power <= 0 && !IsDead();
    }
    float GetSpeedMultiplier() const noexcept
    {
        return IsSlowed() ? 0.5f : 1.0f;
    }
    bool HasShield() const noexcept
    {
        return Power > 0;
    }
    int32_t GetHitsAbsorbed() const noexcept
    {
        return HitsAbsorbed;
    }
    int32_t GetHealthDrained() const noexcept
    {
        return HealthDrained;
    }
    int32_t GetRechargeEvents() const noexcept
    {
        return RechargeEvents;
    }

    /// 玩家附近是否有「有电」的电网节点：耗电机器 / 电线杆 / 正在烧燃料的发电机。
    static bool IsNearPower(const Sim::SimWorld& World, std::int32_t TileX, std::int32_t TileY);

    std::string FormatSummary() const;

private:
    std::int32_t Power = MaxPower;
    std::int32_t Health = MaxHealth;
    std::int32_t RegenCounter = 0;
    std::int32_t DrainCounter = 0;
    std::int32_t HitsAbsorbed = 0;
    std::int32_t HealthDrained = 0;
    std::int32_t RechargeEvents = 0;
};

struct FCombatTickResult
{
    std::int32_t PlayerHits = 0;
    std::int32_t EnemiesKilled = 0;
    std::int32_t TurretShots = 0;
    std::int32_t EnemiesInRange = 0;
    bool bShieldDropped = false;
    bool bPlayerDied = false;
};

class FCombatModel
{
public:
    static constexpr std::int32_t MaxEnemies = 64;
    /// S10.5：20 → 12（炮塔 3 发打死，原 4 发）。
    static constexpr std::int32_t EnemyMaxHealth = 12;
    /// 0.9 格/秒（10 Hz 下每 tick 90 毫格）。
    static constexpr std::int32_t EnemyMoveMilliPerTick = 90;
    /// 6 格仇恨半径（S10.5：10 格 → 6 格）。
    static constexpr std::int32_t AggroRangeMilli = 6000;
    /// 1.3 格内开始攻击。
    static constexpr std::int32_t AttackRangeMilli = 1300;
    /// 每 20 tick（2 s）攻击一次（S10.5：1 s → 2 s）。
    static constexpr std::int32_t AttackCooldownTicks = 20;
    static constexpr std::int32_t PatrolSpanMilli = 4000;

    // ---- S10.5 低频环境威胁（-p1ref 专用；替代原 90 s 定时波次）----
    /// 每 300 s（3000 tick）刷 1 个拾荒者。
    static constexpr std::int32_t AmbientIntervalTicks = 3000;
    /// 开局前 5 分钟不刷（第一次到期 = 300 s）。
    static constexpr std::int32_t AmbientFirstSpawnTicks = 3000;
    /// 全场同时存活上限。
    static constexpr std::int32_t AmbientMaxAlive = 2;
    /// 生成在玩家 12–20 格外（正方向 4 向，保证格距就是半径）。
    static constexpr std::int32_t AmbientMinTiles = 12;
    static constexpr std::int32_t AmbientMaxTiles = 20;

    void Clear();
    void SetSeed(std::uint32_t InSeed);

    /// 以中心点周围 4 格环生成 Count 个敌人；返回实际生成数。位置确定（同种子同结果）。
    std::int32_t SpawnWave(Sim::SimWorld& World, std::int32_t Count, std::int32_t CenterTileX,
                           std::int32_t CenterTileY, std::int32_t SpreadTiles = 4);
    /// 在指定地块中心生成 1 个敌人。
    std::int32_t SpawnEnemyAt(std::int32_t TileX, std::int32_t TileY);
    std::int32_t SpawnEnemyMilli(std::int32_t XMilli, std::int32_t YMilli);

    // ---- S10.5 低频环境威胁 -------------------------------------------------

    /**
     * 开启低频环境威胁：每 AmbientIntervalTicks 到期时，在玩家 AmbientMinTiles–MaxTiles
     * 格外生成 1 个拾荒者；全场同时存活 ≤ AmbientMaxAlive。
     * 第一次到期 = CurrentTick + AmbientFirstSpawnTicks（开局 5 分钟内不刷）。
     */
    void EnableAmbientThreat(std::uint64_t CurrentTick);
    void DisableAmbientThreat();

    /**
     * Phase 2 昼夜：夜间威胁权重略升。默认就是 AmbientIntervalTicks；
     * 表现层按夜晚权重把间隔调短（例如 3000 → 2400 tick），不改变其它规则。
     */
    void SetAmbientThreatIntervalTicks(std::int32_t Ticks);
    std::int32_t GetAmbientThreatIntervalTicks() const noexcept
    {
        return AmbientIntervalTicksCurrent;
    }

    bool IsAmbientThreatEnabled() const noexcept
    {
        return bAmbientThreatEnabled;
    }
    std::uint64_t GetAmbientThreatNextTick() const noexcept
    {
        return AmbientNextTick;
    }
    std::int32_t GetAmbientSpawnedCount() const noexcept
    {
        return AmbientSpawned;
    }
    std::int32_t GetAmbientSkippedCount() const noexcept
    {
        return AmbientSkipped;
    }

    /**
     * 每个固定步调用一次。返回 1=本次生成了 1 个，0=未到期，-1=到期但被存活上限挡掉。
     * OutDetail 是给日志/验收用的一行说明（生成位置/格距/存活数）。
     */
    std::int32_t PollAmbientThreat(Sim::SimWorld& World, std::uint64_t CurrentTick,
                                   std::int32_t PlayerTileX, std::int32_t PlayerTileY,
                                   std::string* OutDetail);

    /**
     * 推进 Steps 个固定步。PlayerXMilli/PlayerYMilli 是玩家位置（1/1000 格）。
     * 敌人先动/攻击，然后所有炮塔按 EntityId 顺序开火。
     */
    FCombatTickResult Tick(Sim::SimWorld& World, std::int32_t Steps,
                           FPlayerSurvival& Survival, std::int32_t PlayerXMilli,
                           std::int32_t PlayerYMilli);

    const std::vector<FCombatEnemy>& GetEnemies() const noexcept
    {
        return Enemies;
    }
    std::int32_t GetAliveCount() const noexcept;
    std::int32_t GetSpawnedCount() const noexcept
    {
        return SpawnedCount;
    }
    std::int32_t GetKills() const noexcept
    {
        return Kills;
    }
    std::int32_t GetTotalShots() const noexcept
    {
        return TotalShots;
    }
    std::int32_t GetLastPlayerHits() const noexcept
    {
        return LastPlayerHits;
    }
    std::int32_t GetShotsFor(Sim::EntityId TurretId) const noexcept;
    std::int32_t CountEnemiesWithinMilli(std::int32_t XMilli, std::int32_t YMilli,
                                         std::int32_t RangeMilli) const noexcept;

    /// 当前世界的炮塔状态（按机器槽位顺序）。
    std::vector<FCombatTurretState> BuildTurretStates(const Sim::SimWorld& World) const;
    std::int32_t CountTurrets(const Sim::SimWorld& World, bool bPowered,
                              std::int32_t* OutUnpowered = nullptr) const;

    std::string FormatSummary(const Sim::SimWorld& World) const;

private:
    static std::int32_t DistanceSquaredMilli(std::int32_t AX, std::int32_t AY, std::int32_t BX,
                                             std::int32_t BY) noexcept;
    void MoveToward(FCombatEnemy& Enemy, std::int32_t TargetX, std::int32_t TargetY,
                    std::int32_t SpeedMilli);
    std::uint32_t NextRandom();

    std::vector<FCombatEnemy> Enemies;
    std::unordered_map<std::uint32_t, std::int32_t> TurretCooldowns;
    std::unordered_map<std::uint32_t, std::int32_t> TurretShots;
    std::uint32_t Seed = 1;
    std::uint32_t RngState = 1;
    std::int32_t NextEnemyId = 1;
    std::int32_t SpawnedCount = 0;
    std::int32_t Kills = 0;
    std::int32_t TotalShots = 0;
    std::int32_t LastPlayerHits = 0;
    // S10.5 低频环境威胁状态（Clear() 会一起复位）。
    bool bAmbientThreatEnabled = false;
    /// 当前生效的环境威胁间隔（Phase 2：夜间由表现层调短；默认 = AmbientIntervalTicks）。
    std::int32_t AmbientIntervalTicksCurrent = AmbientIntervalTicks;
    std::uint64_t AmbientNextTick = 0;
    std::int32_t AmbientSpawned = 0;
    std::int32_t AmbientSkipped = 0;
};

} // namespace World::Game
