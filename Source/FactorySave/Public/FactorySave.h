// FactorySave - module interface header.
//
// S4 的实现在 Core/（引擎无关，纯 C++20），S5 的 UE 适配层从这里接入：
//   #include "FactorySave/Core/SaveFormat.h"   // SaveGame / PlayerSave / 常量
//   #include "FactorySave/Core/SaveWriter.h"   // WriteFile（原子写 + 三备份）
//   #include "FactorySave/Core/SaveReader.h"   // LoadWithBackup（坏档回退）
//   #include "FactorySave/Core/Migration.h"    // 只向上迁移
//
// Core 不 include 任何 Unreal 头文件；模块壳（本文件/FactorySave.cpp）只负责
// IMPLEMENT_MODULE，S5 可以在 FactorySave 模块里加 UGameInstanceSubsystem 包装。
#pragma once
