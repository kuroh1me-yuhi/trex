# -*- coding: utf-8 -*-
"""W5 · 源码补丁：树碰撞盒缩小 + world.veg.collision 取证命令 + 地形编辑后重建草。

幂等：每处替换都先断言「旧文本在 / 新文本不在」，跑第二遍会自动跳过。
用法：python Tools/art/w5_patch_source.py
"""
import io
import os
import sys

CPP = r"E:/gameset/Source/FactoryGame/Private/FactoryVegetationScatter.cpp"
HDR = r"E:/gameset/Source/FactoryGame/Public/FactoryVegetationScatter.h"

report = []


def read(path):
    with io.open(path, "r", encoding="utf-8", newline="") as f:
        return f.read().replace("\r\n", "\n")


def write(path, text):
    # 源文件是 CRLF（UE 工程统一），写回时保持 CRLF
    with io.open(path, "w", encoding="utf-8", newline="\r\n") as f:
        f.write(text)


def patch(path, label, old, new):
    text = read(path)
    if new in text:
        report.append("%-28s SKIP (already patched)" % label)
        return True
    count = text.count(old)
    if count != 1:
        report.append("%-28s FAIL (old text found %d times)" % (label, count))
        return False
    write(path, text.replace(old, new, 1))
    report.append("%-28s OK" % label)
    return True


# ---------------------------------------------------------------- 1. 树碰撞盒
OLD_COLL = """\t\t\t// W4 collision: give the imported tree a simple trunk box the first time the bucket is
\t\t\t// built (the FBX static import carries no simple collision). bUseComplexAsSimpleCollision
\t\t\t// stays false, so the ~100 k-triangle canopy is never used as a query body.
\t\t\tif (UBodySetup* Body = Mesh->GetBodySetup())
\t\t\t{
\t\t\t\tif (Body->AggGeom.BoxElems.Num() == 0 && Body->AggGeom.ConvexElems.Num() == 0 &&
\t\t\t\t    Body->AggGeom.SphereElems.Num() == 0)
\t\t\t\t{
\t\t\t\t\tconst FBox MeshBox = Mesh->GetBoundingBox();
\t\t\t\t\tconst FVector Size = MeshBox.GetSize();
\t\t\t\t\tFKBoxElem Trunk;
\t\t\t\t\tTrunk.X = FMath::Max(60.0f, static_cast<float>(Size.X) * 0.08f);
\t\t\t\t\tTrunk.Y = FMath::Max(60.0f, static_cast<float>(Size.Y) * 0.08f);
\t\t\t\t\tTrunk.Z = FMath::Max(200.0f, static_cast<float>(Size.Z) * 0.5f);
\t\t\t\t\tTrunk.Center = FVector(0.0f, 0.0f, Trunk.Z);
\t\t\t\t\tBody->AggGeom.BoxElems.Add(Trunk);
\t\t\t\t\tBody->InvalidatePhysicsData();
\t\t\t\t\tBody->CreatePhysicsMeshes();
\t\t\t\t\tUE_LOG(LogWorldVeg, Display,
\t\t\t\t\t       TEXT("[W4] simple trunk collision added: %s box=(%.0f,%.0f,%.0f)"),
\t\t\t\t\t       *Mesh->GetName(), Trunk.X, Trunk.Y, Trunk.Z);
\t\t\t\t}
\t\t\t}
"""

NEW_COLL = """\t\t\t// W4 collision: give the imported tree a simple trunk box (the FBX static import carries
\t\t\t// no simple collision). bUseComplexAsSimpleCollision stays false, so the ~100 k-triangle
\t\t\t// canopy is never used as a query body.
\t\t\t//
\t\t\t// W5（甲方「树的碰撞体积太大了」）: the W4 box measured X/Y = 8 % of the mesh footprint,
\t\t\t// Z = 50 % of the height, and its centre sat at +Z instead of +Z/2 - a 17 m oak became a
\t\t\t// 1.36 m x 8.5 m wall that started 4.25 m above the ground. A Megaplant trunk measures
\t\t\t// 3-4 % of the footprint and the first main limbs leave it around 30 % of the height,
\t\t\t// so the body is now clamp(Size * 0.03, 35, 60) cm across, 0.30 * Size.Z tall, and it
\t\t\t// stands ON the ground (centre at half height).
\t\t\t// The box is rewritten (not only added when empty) so a process that already built the
\t\t\t// W4 box does not keep it; a scan with imported convex/sphere bodies keeps them.
\t\t\tif (UBodySetup* Body = Mesh->GetBodySetup())
\t\t\t{
\t\t\t\tconst bool bOnlyOursToTouch = Body->AggGeom.ConvexElems.Num() == 0 &&
\t\t\t\t                              Body->AggGeom.SphereElems.Num() == 0 &&
\t\t\t\t                              Body->AggGeom.BoxElems.Num() <= 1;
\t\t\t\tif (bOnlyOursToTouch)
\t\t\t\t{
\t\t\t\t\tconst FBox MeshBox = Mesh->GetBoundingBox();
\t\t\t\t\tconst FVector Size = MeshBox.GetSize();
\t\t\t\t\tFKBoxElem Trunk;
\t\t\t\t\tTrunk.X = FMath::Clamp(static_cast<float>(Size.X) * 0.03f, 35.0f, 60.0f);
\t\t\t\t\tTrunk.Y = FMath::Clamp(static_cast<float>(Size.Y) * 0.03f, 35.0f, 60.0f);
\t\t\t\t\tTrunk.Z = FMath::Max(150.0f, static_cast<float>(Size.Z) * 0.30f);
\t\t\t\t\tTrunk.Center = FVector(0.0f, 0.0f, Trunk.Z * 0.5f);
\t\t\t\t\tconst bool bWasEmpty = Body->AggGeom.BoxElems.Num() == 0;
\t\t\t\t\tconst bool bAlreadyRight =
\t\t\t\t\t    !bWasEmpty && FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].X, Trunk.X) &&
\t\t\t\t\t    FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].Y, Trunk.Y) &&
\t\t\t\t\t    FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].Z, Trunk.Z);
\t\t\t\t\tif (bWasEmpty || !bAlreadyRight)
\t\t\t\t\t{
\t\t\t\t\t\tBody->AggGeom.BoxElems.Reset();
\t\t\t\t\t\tBody->AggGeom.BoxElems.Add(Trunk);
\t\t\t\t\t\tBody->InvalidatePhysicsData();
\t\t\t\t\t\tBody->CreatePhysicsMeshes();
\t\t\t\t\t\tUE_LOG(LogWorldVeg, Display,
\t\t\t\t\t\t       TEXT("[W5] trunk collision %s: meshBox=(%.0f,%.0f,%.0f) ")
\t\t\t\t\t\t       TEXT("box=(%.0f,%.0f,%.0f) centerZ=%.0f complexAsSimple=%d"),
\t\t\t\t\t\t       *Mesh->GetName(), Size.X, Size.Y, Size.Z, Trunk.X, Trunk.Y, Trunk.Z,
\t\t\t\t\t\t       Trunk.Center.Z, Body->bUseComplexAsSimpleCollision ? 1 : 0);
\t\t\t\t\t}
\t\t\t\t}
\t\t\t}
"""

# ---------------------------------------------------------------- 2. 取证命令
OLD_CMD = """static FAutoConsoleCommandWithWorldAndArgs GWorldVegRebuildCommand(
    TEXT("world.veg.rebuild"),
    TEXT("E2b: rebuild the scatter window now"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
\t        if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
\t        {
\t\t        Veg->Rebuild(/*bForce=*/true);
\t        }
        }));
"""

NEW_CMD = OLD_CMD + """
/**
 * W5：树的碰撞体取证。打印每个树的 HISM 桶实际生效的简单碰撞盒（cm）、实例数、碰撞 profile
 * 和 bUseComplexAsSimpleCollision，改前/改后各跑一次就是「碰撞盒前后尺寸」的证据。
 */
static FAutoConsoleCommandWithWorldAndArgs GWorldVegCollisionCommand(
    TEXT("world.veg.collision"),
    TEXT("W5: print every collidable bucket's simple-collision box in cm"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
\t        AFactoryVegetationScatter* Scatter = nullptr;
\t        for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
\t        {
\t\t        Scatter = *It;
\t\t        break;
\t        }
\t        if (Scatter == nullptr)
\t        {
\t\t        UE_LOG(LogWorldVeg, Display, TEXT("[W5] collision: no scatter actor"));
\t\t        return;
\t        }
\t        int32 Printed = 0;
\t        int32 Collidable = 0;
\t        const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
\t            Scatter->GetBuckets();
\t        for (int32 Index = 0; Index < Buckets.Num(); ++Index)
\t        {
\t\t        UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
\t\t        if (Bucket == nullptr || Bucket->GetStaticMesh() == nullptr)
\t\t        {
\t\t\t        continue;
\t\t        }
\t\t        const bool bQuery = Bucket->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
\t\t        if (!bQuery)
\t\t        {
\t\t\t        continue;
\t\t        }
\t\t        ++Collidable;
\t\t        UBodySetup* Body = Bucket->GetStaticMesh()->GetBodySetup();
\t\t        const FBox MeshBox = Bucket->GetStaticMesh()->GetBoundingBox();
\t\t        if (Body == nullptr || Body->AggGeom.BoxElems.Num() == 0)
\t\t        {
\t\t\t        UE_LOG(LogWorldVeg, Display,
\t\t\t               TEXT("[W5] collision bucket %d layer=%d mesh=%s instances=%d NO-BOX"),
\t\t\t               Index, static_cast<int32>(Scatter->GetBucketLayer(Index)),
\t\t\t               *Bucket->GetStaticMesh()->GetName(), Bucket->GetInstanceCount());
\t\t\t        continue;
\t\t        }
\t\t        for (const FKBoxElem& Box : Body->AggGeom.BoxElems)
\t\t        {
\t\t\t        ++Printed;
\t\t\t        UE_LOG(LogWorldVeg, Display,
\t\t\t               TEXT("[W5] collision bucket %d layer=%d mesh=%s instances=%d ")
\t\t\t               TEXT("meshBox=(%.0f,%.0f,%.0f) box=(%.0f,%.0f,%.0f) centerZ=%.0f ")
\t\t\t               TEXT("profile=%s complexAsSimple=%d"),
\t\t\t               Index, static_cast<int32>(Scatter->GetBucketLayer(Index)),
\t\t\t               *Bucket->GetStaticMesh()->GetName(), Bucket->GetInstanceCount(),
\t\t\t               static_cast<float>(MeshBox.GetSize().X),
\t\t\t               static_cast<float>(MeshBox.GetSize().Y),
\t\t\t               static_cast<float>(MeshBox.GetSize().Z), Box.X, Box.Y, Box.Z,
\t\t\t               Box.Center.Z,
\t\t\t               *Bucket->GetCollisionProfileName().ToString(),
\t\t\t               Body->bUseComplexAsSimpleCollision ? 1 : 0);
\t\t        }
\t        }
\t        UE_LOG(LogWorldVeg, Display,
\t               TEXT("[W5] collision: collidableBuckets=%d boxes=%d"), Collidable, Printed);
        }));
"""

# ---------------------------------------------------------------- 3. 草悬空
OLD_TICK = """\tif (!Scatter.IsValid())
\t{
\t\tFActorSpawnParameters Params;
\t\tParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
\t\tScatter = World->SpawnActor<AFactoryVegetationScatter>(
\t\t    AFactoryVegetationScatter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator,
\t\t    Params);
\t\tLastChunk = FIntPoint(MAX_int32, MAX_int32);
\t}
"""

NEW_TICK = OLD_TICK + """
\t// W5（甲方：打包图里天空里有悬空草丛）: the rebuild trigger above is the camera's 64 m chunk,
\t// so a terrain EDIT that moved the ground leaves every grass / prop / tree instance where the
\t// old surface was - the terrain component rebuilds its chunks, the vegetation never learns.
\t// Watch the terrain components' edit-rebuild counters, wait for the pending edit rebuilds to
\t// drain, then re-scatter once the surface has settled.
\tif (AFactoryWorldView* View = FindWorldView(World))
\t{
\t\tint32 Edits = View->GetTerrainEditRebuildCount();
\t\tbool bTerrainBusy = false;
\t\tif (UFactoryTerrainMeshComponent* NearMesh = View->GetTerrainMeshComponent())
\t\t{
\t\t\tbTerrainBusy = NearMesh->HasPendingEditRebuild();
\t\t}
\t\tif (UFactoryTerrainLodComponent* Lod = View->GetTerrainLodComponent())
\t\t{
\t\t\t// 中景/远场的编辑重建也计入（该组件没有排队查询接口；近景的排队上面已经看过）
\t\t\tEdits += Lod->GetEditRebuildCount();
\t\t}
\t\tif (Edits != LastTerrainEditCount)
\t\t{
\t\t\tLastTerrainEditCount = Edits;
\t\t\tTerrainEditSettleSeconds = 0.35f;
\t\t\tbTerrainEditPending = true;
\t\t}
\t\tif (bTerrainEditPending)
\t\t{
\t\t\tTerrainEditSettleSeconds -= DeltaTime;
\t\t\tif (TerrainEditSettleSeconds <= 0.0f && !bTerrainBusy)
\t\t\t{
\t\t\t\tbTerrainEditPending = false;
\t\t\t\tLastChunk = FIntPoint(MAX_int32, MAX_int32);
\t\t\t\tRebuild(/*bForce=*/true);
\t\t\t\tUE_LOG(LogWorldVeg, Display,
\t\t\t\t       TEXT("[W5] terrain edits settled (%d edit rebuilds): vegetation re-scattered so ")
\t\t\t\t       TEXT("nothing follows the old surface"), Edits);
\t\t\t\treturn;
\t\t\t}
\t\t}
\t}
"""

OLD_MEMBERS = """private:
\tTWeakObjectPtr<AFactoryVegetationScatter> Scatter;
\tFIntPoint LastChunk = FIntPoint(MAX_int32, MAX_int32);
\tFVector LastCamera = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
\tdouble LastRebuildSeconds = 0.0;
\tint32 RebuildCount = 0;
};
"""

NEW_MEMBERS = """private:
\tTWeakObjectPtr<AFactoryVegetationScatter> Scatter;
\tFIntPoint LastChunk = FIntPoint(MAX_int32, MAX_int32);
\tFVector LastCamera = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
\tdouble LastRebuildSeconds = 0.0;
\tint32 RebuildCount = 0;

\t/**
\t * W5 草悬空：地形组件「编辑触发重建」的累计计数（近景 + LOD）。它一变就说明地面几何被
\t * 改过，旧实例已经悬空；等 TerrainEditSettleSeconds 内不再有新重建（且没有排队中的编辑块）
\t * 再重建一次散射。
\t */
\tint32 LastTerrainEditCount = 0;
\tfloat TerrainEditSettleSeconds = 0.0f;
\tbool bTerrainEditPending = false;
};
"""

ok = True
ok &= patch(CPP, "tree trunk collision", OLD_COLL, NEW_COLL)
ok &= patch(CPP, "world.veg.collision cmd", OLD_CMD, NEW_CMD)
ok &= patch(CPP, "terrain-edit rebuild", OLD_TICK, NEW_TICK)
ok &= patch(HDR, "subsystem members", OLD_MEMBERS, NEW_MEMBERS)

for line in report:
    print(line)
print("RESULT:", "OK" if ok else "FAILED")
sys.exit(0 if ok else 1)
