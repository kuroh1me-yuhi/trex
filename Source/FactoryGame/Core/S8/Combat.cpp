// world - S8 战斗与电量生存实现。
#include "FactoryGame/Core/S8/Combat.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace World::Game
{
namespace
{

constexpr std::int32_t MilliPerTile = 1000;

std::int32_t AbsInt(std::int32_t Value)
{
    return Value < 0 ? -Value : Value;
}

std::int32_t SignOf(std::int32_t Value)
{
    return Value > 0 ? 1 : (Value < 0 ? -1 : 0);
}

} // namespace

// ---------------------------------------------------------------------------
// FPlayerSurvival
// ---------------------------------------------------------------------------

void FPlayerSurvival::Reset()
{
    Power = MaxPower;
    Health = MaxHealth;
    RegenCounter = 0;
    DrainCounter = 0;
    HitsAbsorbed = 0;
    HealthDrained = 0;
    RechargeEvents = 0;
}

void FPlayerSurvival::SetFromSaved(std::uint8_t InHealth, std::uint8_t InPower)
{
    Health = std::clamp<std::int32_t>(static_cast<std::int32_t>(InHealth), 0, MaxHealth);
    Power = std::clamp<std::int32_t>(static_cast<std::int32_t>(InPower), 0, MaxPower);
    RegenCounter = 0;
    DrainCounter = 0;
}

bool FPlayerSurvival::ApplyHit(std::int32_t Damage)
{
    if (Damage <= 0 || IsDead())
    {
        return false;
    }
    if (Power > 0)
    {
        ++HitsAbsorbed;
        Power -= Damage * ShieldCostPerHit;
        if (Power <= 0)
        {
            Power = 0;
            return true;
        }
        return false;
    }
    Health = std::max<std::int32_t>(0, Health - Damage);
    return false;
}

FSurvivalTickResult FPlayerSurvival::Tick(const Sim::SimWorld& World, std::int32_t TileX,
                                          std::int32_t TileY)
{
    FSurvivalTickResult Result;
    Result.Power = Power;
    Result.Health = Health;
    if (IsDead())
    {
        Result.bDied = true;
        return Result;
    }

    const bool bNearPower = IsNearPower(World, TileX, TileY);
    if (Power <= 0 && !bNearPower)
    {
        ++DrainCounter;
        if (DrainCounter >= HealthDrainTicks)
        {
            DrainCounter = 0;
            Health = std::max<std::int32_t>(0, Health - 1);
            ++HealthDrained;
            Result.bHealthDrained = true;
            if (Health <= 0)
            {
                Result.bDied = true;
            }
        }
    }
    else
    {
        DrainCounter = 0;
    }

    if (bNearPower && Power < MaxPower)
    {
        ++RegenCounter;
        if (RegenCounter >= RechargeTicks)
        {
            RegenCounter = 0;
            Power = std::min<std::int32_t>(MaxPower, Power + RechargeAmount);
            ++RechargeEvents;
            Result.bRecharged = true;
        }
    }
    else
    {
        RegenCounter = 0;
    }

    Result.Power = Power;
    Result.Health = Health;
    return Result;
}

bool FPlayerSurvival::IsNearPower(const Sim::SimWorld& World, std::int32_t TileX, std::int32_t TileY)
{
    for (const Sim::Machine& Machine : World.Machines())
    {
        if (!Machine.bAlive || Machine.SupplyPercent == 0)
        {
            continue;
        }
        const std::int32_t Left = Machine.X;
        const std::int32_t Bottom = Machine.Y;
        const std::int32_t Right = Machine.X + Machine.EffectiveWidth() - 1;
        const std::int32_t Top = Machine.Y + Machine.EffectiveHeight() - 1;
        const std::int32_t ClampedX = std::clamp(TileX, Left, Right);
        const std::int32_t ClampedY = std::clamp(TileY, Bottom, Top);
        const std::int32_t Distance = std::max(AbsInt(TileX - ClampedX), AbsInt(TileY - ClampedY));

        if (Machine.IsPowerPole())
        {
            const std::int32_t Radius = Machine.SupplyRadius > 0 ? Machine.SupplyRadius : 6;
            if (Distance <= Radius + 1)
            {
                return true;
            }
        }
        else if (Machine.IsGenerator())
        {
            // 正在烧燃料的发电机本身就是一个可站的「充电桩」。
            if (Machine.bFuelActive && Distance <= 8)
            {
                return true;
            }
        }
        else if (Machine.ConsumeKw > 0 && Distance <= 6)
        {
            return true;
        }
    }
    return false;
}

std::string FPlayerSurvival::FormatSummary() const
{
    char Buffer[192];
    std::snprintf(Buffer, sizeof(Buffer),
                  "shield=%d/%d hp=%d/%d slowed=%d hits=%d healthDrained=%d recharges=%d",
                  Power, MaxPower, Health, MaxHealth, IsSlowed() ? 1 : 0, HitsAbsorbed,
                  HealthDrained, RechargeEvents);
    return std::string(Buffer);
}

// ---------------------------------------------------------------------------
// FCombatModel
// ---------------------------------------------------------------------------

void FCombatModel::Clear()
{
    Enemies.clear();
    TurretCooldowns.clear();
    TurretShots.clear();
    SpawnedCount = 0;
    Kills = 0;
    TotalShots = 0;
    LastPlayerHits = 0;
    NextEnemyId = 1;
    RngState = Seed != 0 ? Seed : 1u;
    bAmbientThreatEnabled = false;
    AmbientNextTick = 0;
    AmbientSpawned = 0;
    AmbientSkipped = 0;
}

void FCombatModel::SetSeed(std::uint32_t InSeed)
{
    Seed = InSeed != 0 ? InSeed : 1u;
    Clear();
}

std::uint32_t FCombatModel::NextRandom()
{
    // xorshift32：快、确定、无需 <random> 的平台差异。
    RngState ^= RngState << 13;
    RngState ^= RngState >> 17;
    RngState ^= RngState << 5;
    return RngState;
}

std::int32_t FCombatModel::SpawnWave(Sim::SimWorld& World, std::int32_t Count,
                                     std::int32_t CenterTileX, std::int32_t CenterTileY,
                                     std::int32_t SpreadTiles)
{
    (void)World;
    Count = std::clamp<std::int32_t>(Count, 0, MaxEnemies - static_cast<std::int32_t>(Enemies.size()));
    SpreadTiles = std::max<std::int32_t>(1, SpreadTiles);
    // 16 方向单位圆（×1000），整数播种，避免浮点跨平台差异。
    static const std::int32_t Directions[16][2] = {
        {1000, 0},   {924, 383},  {707, 707},  {383, 924},  {0, 1000},   {-383, 924},
        {-707, 707}, {-924, 383}, {-1000, 0},  {-924, -383}, {-707, -707}, {-383, -924},
        {0, -1000},  {383, -924}, {707, -707}, {924, -383},
    };

    std::int32_t Spawned = 0;
    for (std::int32_t Index = 0; Index < Count; ++Index)
    {
        const std::uint32_t Jitter = NextRandom();
        const std::int32_t Direction = static_cast<std::int32_t>((Index + Jitter % 3) % 16);
        const std::int32_t RadiusMilli =
            (SpreadTiles * MilliPerTile) + static_cast<std::int32_t>(Jitter % 700u);
        const std::int32_t X = CenterTileX * MilliPerTile +
                               Directions[Direction][0] * RadiusMilli / MilliPerTile;
        const std::int32_t Y = CenterTileY * MilliPerTile +
                               Directions[Direction][1] * RadiusMilli / MilliPerTile;
        if (SpawnEnemyMilli(X, Y) >= 0)
        {
            ++Spawned;
        }
    }
    return Spawned;
}

std::int32_t FCombatModel::SpawnEnemyAt(std::int32_t TileX, std::int32_t TileY)
{
    return SpawnEnemyMilli(TileX * MilliPerTile + 500, TileY * MilliPerTile + 500);
}

std::int32_t FCombatModel::SpawnEnemyMilli(std::int32_t XMilli, std::int32_t YMilli)
{
    if (static_cast<std::int32_t>(Enemies.size()) >= MaxEnemies)
    {
        return -1;
    }
    FCombatEnemy Enemy;
    Enemy.Id = NextEnemyId++;
    Enemy.XMilli = XMilli;
    Enemy.YMilli = YMilli;
    Enemy.HomeXMilli = XMilli;
    Enemy.HomeYMilli = YMilli;
    Enemy.PatrolTargetXMilli = XMilli + PatrolSpanMilli;
    Enemy.PatrolTargetYMilli = YMilli;
    Enemy.Health = EnemyMaxHealth;
    Enemy.MaxHealth = EnemyMaxHealth;
    Enemy.State = EEnemyState::Patrol;
    Enemies.push_back(Enemy);
    ++SpawnedCount;
    return Enemy.Id;
}

void FCombatModel::EnableAmbientThreat(std::uint64_t CurrentTick)
{
    bAmbientThreatEnabled = true;
    AmbientIntervalTicksCurrent = AmbientIntervalTicks;
    AmbientNextTick = CurrentTick + static_cast<std::uint64_t>(AmbientFirstSpawnTicks);
    AmbientSpawned = 0;
    AmbientSkipped = 0;
}

void FCombatModel::DisableAmbientThreat()
{
    bAmbientThreatEnabled = false;
    AmbientNextTick = 0;
}

void FCombatModel::SetAmbientThreatIntervalTicks(std::int32_t Ticks)
{
    // 10 Hz 固定步：下限 60 s、上限 1 h，防止表现层传进 0 / 负数导致每 tick 刷怪。
    AmbientIntervalTicksCurrent = Ticks < 600 ? 600 : (Ticks > 36000 ? 36000 : Ticks);
}

std::int32_t FCombatModel::PollAmbientThreat(Sim::SimWorld& World, std::uint64_t CurrentTick,
                                             std::int32_t PlayerTileX, std::int32_t PlayerTileY,
                                             std::string* OutDetail)
{
    (void)World; // 拾荒者只落在开阔地表格上，不查机器/地形占位。
    if (!bAmbientThreatEnabled)
    {
        return 0;
    }
    if (CurrentTick < AmbientNextTick)
    {
        return 0;
    }
    AmbientNextTick = CurrentTick + static_cast<std::uint64_t>(AmbientIntervalTicksCurrent);

    // 全场同时存活上限：满了就跳过这一次，不累计、不叠怪（低频环境威胁）。
    const std::int32_t Alive = GetAliveCount();
    if (Alive >= AmbientMaxAlive)
    {
        ++AmbientSkipped;
        if (OutDetail != nullptr)
        {
            char Buffer[160];
            std::snprintf(Buffer, sizeof(Buffer),
                          "skipped: alive=%d/%d at cap, next check in %d s", Alive, AmbientMaxAlive,
                          AmbientIntervalTicksCurrent / 10);
            *OutDetail = Buffer;
        }
        return -1;
    }

    // 4 个正方向：格距就是半径，避免斜向单位向量的取整口径歧义。
    static const std::int32_t Directions[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    const std::uint32_t Roll = NextRandom();
    const std::int32_t Direction = static_cast<std::int32_t>(Roll % 4u);
    const std::int32_t Span = AmbientMaxTiles - AmbientMinTiles + 1;
    const std::int32_t RadiusTiles =
        AmbientMinTiles + static_cast<std::int32_t>((Roll >> 8) % static_cast<std::uint32_t>(Span));
    const std::int32_t SpawnX = PlayerTileX + Directions[Direction][0] * RadiusTiles;
    const std::int32_t SpawnY = PlayerTileY + Directions[Direction][1] * RadiusTiles;

    const std::int32_t EnemyId = SpawnEnemyAt(SpawnX, SpawnY);
    if (EnemyId < 0)
    {
        ++AmbientSkipped;
        if (OutDetail != nullptr)
        {
            *OutDetail = "skipped: enemy array is full";
        }
        return -1;
    }
    ++AmbientSpawned;
    if (OutDetail != nullptr)
    {
        char Buffer[192];
        std::snprintf(Buffer, sizeof(Buffer),
                      "spawned id=%d at (%d,%d) d=%d tiles alive=%d/%d spawned=%d", EnemyId, SpawnX,
                      SpawnY, RadiusTiles, GetAliveCount(), AmbientMaxAlive, AmbientSpawned);
        *OutDetail = Buffer;
    }
    return 1;
}

std::int32_t FCombatModel::DistanceSquaredMilli(std::int32_t AX, std::int32_t AY, std::int32_t BX,
                                                std::int32_t BY) noexcept
{
    const std::int64_t DeltaX = static_cast<std::int64_t>(AX) - BX;
    const std::int64_t DeltaY = static_cast<std::int64_t>(AY) - BY;
    const std::int64_t DistanceSq = DeltaX * DeltaX + DeltaY * DeltaY;
    return static_cast<std::int32_t>(std::min<std::int64_t>(DistanceSq, 0x7FFFFFFF));
}

void FCombatModel::MoveToward(FCombatEnemy& Enemy, std::int32_t TargetX, std::int32_t TargetY,
                              std::int32_t SpeedMilli)
{
    const std::int32_t DeltaX = TargetX - Enemy.XMilli;
    const std::int32_t DeltaY = TargetY - Enemy.YMilli;
    if (AbsInt(DeltaX) > SpeedMilli)
    {
        Enemy.XMilli += SignOf(DeltaX) * SpeedMilli;
    }
    else
    {
        Enemy.XMilli = TargetX;
    }
    if (AbsInt(DeltaY) > SpeedMilli)
    {
        Enemy.YMilli += SignOf(DeltaY) * SpeedMilli;
    }
    else
    {
        Enemy.YMilli = TargetY;
    }
    Enemy.FacingXMilli = DeltaX;
    Enemy.FacingYMilli = DeltaY;
}

FCombatTickResult FCombatModel::Tick(Sim::SimWorld& World, std::int32_t Steps,
                                     FPlayerSurvival& Survival, std::int32_t PlayerXMilli,
                                     std::int32_t PlayerYMilli)
{
    FCombatTickResult Result;
    LastPlayerHits = 0;
    for (std::int32_t Step = 0; Step < Steps; ++Step)
    {
        // 1) 敌人：巡逻 / 追击 / 攻击（先动）。
        for (FCombatEnemy& Enemy : Enemies)
        {
            if (!Enemy.IsAlive())
            {
                continue;
            }
            if (Enemy.AttackCooldown > 0)
            {
                --Enemy.AttackCooldown;
            }

            const std::int32_t DistanceSq =
                DistanceSquaredMilli(Enemy.XMilli, Enemy.YMilli, PlayerXMilli, PlayerYMilli);
            const bool bAggro = !Survival.IsDead() && DistanceSq <= AggroRangeMilli * AggroRangeMilli;

            if (bAggro && DistanceSq <= AttackRangeMilli * AttackRangeMilli)
            {
                Enemy.State = EEnemyState::Attack;
                if (Enemy.AttackCooldown <= 0)
                {
                    Enemy.AttackCooldown = AttackCooldownTicks;
                    const bool bBrokeShield = Survival.ApplyHit(1);
                    ++Result.PlayerHits;
                    LastPlayerHits = Result.PlayerHits;
                    if (bBrokeShield)
                    {
                        Result.bShieldDropped = true;
                    }
                    if (Survival.IsDead())
                    {
                        Result.bPlayerDied = true;
                    }
                }
                continue;
            }

            if (bAggro)
            {
                Enemy.State = EEnemyState::Chase;
                MoveToward(Enemy, PlayerXMilli, PlayerYMilli, EnemyMoveMilliPerTick);
                continue;
            }

            // 巡逻：在出生点与东侧 4 格之间往返；到达后交换目标。
            Enemy.State = EEnemyState::Patrol;
            Enemy.AttackCooldown = 0;
            const std::int32_t TargetDistance =
                DistanceSquaredMilli(Enemy.XMilli, Enemy.YMilli, Enemy.PatrolTargetXMilli,
                                     Enemy.PatrolTargetYMilli);
            if (TargetDistance <= 200 * 200)
            {
                if (Enemy.PatrolTargetXMilli > Enemy.HomeXMilli)
                {
                    Enemy.PatrolTargetXMilli = Enemy.HomeXMilli;
                }
                else
                {
                    Enemy.PatrolTargetXMilli = Enemy.HomeXMilli + PatrolSpanMilli;
                }
                Enemy.PatrolTargetYMilli = Enemy.HomeYMilli;
            }
            MoveToward(Enemy, Enemy.PatrolTargetXMilli, Enemy.PatrolTargetYMilli,
                       EnemyMoveMilliPerTick / 2);
        }

        // 2) 炮塔：按机器槽位顺序，只有有电才开火。
        for (const Sim::Machine& Machine : World.Machines())
        {
            if (!Machine.bAlive || Machine.Kind != Data::MachineKind::Turret)
            {
                continue;
            }
            const std::uint32_t Slot = static_cast<std::uint32_t>(Machine.Id);
            std::int32_t& Cooldown = TurretCooldowns[Slot];
            if (Cooldown > 0)
            {
                --Cooldown;
            }
            if (Machine.SupplyPercent == 0 || Cooldown > 0)
            {
                continue;
            }
            const Data::MachineDef* Def = Sim::LookupMachine(Machine.DefId);
            const std::int32_t RangeMilli =
                std::max<std::int32_t>(1, Def != nullptr ? Def->TurretRange : 12) * MilliPerTile;
            const std::int32_t TurretX = (Machine.X * 2 + Machine.EffectiveWidth()) * MilliPerTile / 2;
            const std::int32_t TurretY = (Machine.Y * 2 + Machine.EffectiveHeight()) * MilliPerTile / 2;

            FCombatEnemy* Best = nullptr;
            std::int32_t BestDistanceSq = 0;
            for (FCombatEnemy& Enemy : Enemies)
            {
                if (!Enemy.IsAlive())
                {
                    continue;
                }
                const std::int32_t DistanceSq =
                    DistanceSquaredMilli(Enemy.XMilli, Enemy.YMilli, TurretX, TurretY);
                if (DistanceSq > RangeMilli * RangeMilli)
                {
                    continue;
                }
                ++Result.EnemiesInRange;
                if (Best == nullptr || DistanceSq < BestDistanceSq)
                {
                    Best = &Enemy;
                    BestDistanceSq = DistanceSq;
                }
            }
            if (Best == nullptr)
            {
                continue;
            }

            const std::int32_t Damage = std::max<std::int32_t>(1, Def != nullptr ? Def->TurretDamage : 5);
            Best->Health -= Damage;
            Best->State = Best->Health > 0 ? EEnemyState::Chase : EEnemyState::Dead;
            ++TurretShots[Slot];
            ++TotalShots;
            ++Result.TurretShots;
            Cooldown = std::max<std::int32_t>(1, Def != nullptr ? Def->TurretFireTicks : 4);
            if (Best->Health <= 0)
            {
                ++Kills;
                ++Result.EnemiesKilled;
            }
        }
    }
    Result.PlayerHits = LastPlayerHits;
    if (Result.bShieldDropped)
    {
        // 结果里也反映最终状态，便于上层决定提示。
        Result.bShieldDropped = !Survival.HasShield();
    }
    return Result;
}

std::int32_t FCombatModel::GetAliveCount() const noexcept
{
    std::int32_t Count = 0;
    for (const FCombatEnemy& Enemy : Enemies)
    {
        if (Enemy.IsAlive())
        {
            ++Count;
        }
    }
    return Count;
}

std::int32_t FCombatModel::GetShotsFor(Sim::EntityId TurretId) const noexcept
{
    const auto Found = TurretShots.find(static_cast<std::uint32_t>(TurretId));
    return Found != TurretShots.end() ? Found->second : 0;
}

std::int32_t FCombatModel::CountEnemiesWithinMilli(std::int32_t XMilli, std::int32_t YMilli,
                                                   std::int32_t RangeMilli) const noexcept
{
    std::int32_t Count = 0;
    const std::int32_t RangeSq = RangeMilli * RangeMilli;
    for (const FCombatEnemy& Enemy : Enemies)
    {
        if (Enemy.IsAlive() &&
            DistanceSquaredMilli(Enemy.XMilli, Enemy.YMilli, XMilli, YMilli) <= RangeSq)
        {
            ++Count;
        }
    }
    return Count;
}

std::vector<FCombatTurretState> FCombatModel::BuildTurretStates(const Sim::SimWorld& World) const
{
    std::vector<FCombatTurretState> States;
    for (const Sim::Machine& Machine : World.Machines())
    {
        if (!Machine.bAlive || Machine.Kind != Data::MachineKind::Turret)
        {
            continue;
        }
        const Data::MachineDef* Def = Sim::LookupMachine(Machine.DefId);
        FCombatTurretState State;
        State.Id = Machine.Id;
        State.X = Machine.X;
        State.Y = Machine.Y;
        State.bPowered = Machine.SupplyPercent > 0;
        State.SupplyPercent = Machine.SupplyPercent;
        State.Shots = GetShotsFor(Machine.Id);
        State.RangeMilli =
            std::max<std::int32_t>(1, Def != nullptr ? Def->TurretRange : 12) * MilliPerTile;
        States.push_back(State);
    }
    return States;
}

std::int32_t FCombatModel::CountTurrets(const Sim::SimWorld& World, bool bPowered,
                                         std::int32_t* OutUnpowered) const
{
    std::int32_t Count = 0;
    std::int32_t Unpowered = 0;
    for (const Sim::Machine& Machine : World.Machines())
    {
        if (!Machine.bAlive || Machine.Kind != Data::MachineKind::Turret)
        {
            continue;
        }
        if (Machine.SupplyPercent > 0)
        {
            if (bPowered)
            {
                ++Count;
            }
        }
        else
        {
            ++Unpowered;
        }
    }
    if (OutUnpowered != nullptr)
    {
        *OutUnpowered = Unpowered;
    }
    return bPowered ? Count : Unpowered;
}

std::string FCombatModel::FormatSummary(const Sim::SimWorld& World) const
{
    std::int32_t Unpowered = 0;
    const std::int32_t Powered = CountTurrets(World, true, &Unpowered);
    char Buffer[256];
    std::snprintf(Buffer, sizeof(Buffer),
                  "enemies=%d alive=%d spawned=%d kills=%d shots=%d turrets=%d powered=%d unpowered=%d",
                  static_cast<int>(Enemies.size()), GetAliveCount(), SpawnedCount,
                  static_cast<int>(Kills), static_cast<int>(TotalShots),
                  static_cast<int>(Powered + Unpowered), static_cast<int>(Powered),
                  static_cast<int>(Unpowered));
    return std::string(Buffer);
}

} // namespace World::Game
