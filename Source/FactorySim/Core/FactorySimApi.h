// FactorySimApi.h - export macro for the engine-independent FactorySim core.
//
// The core under Source/FactorySim/Core/ is compiled into the FactorySim module
// (a separate DLL in modular editor/game builds). Any core symbol that another
// module (FactorySave, FactoryGame, FactoryUI, FactoryTools) links against must
// be exported, otherwise MSVC reports LNK2019 for World::Sim::* / World::WorldGen::*.
//
// UBT defines FACTORYSIM_API automatically for every module
// (UEBuildModule.ModuleApiDefine => "FACTORYSIM_API" = DLLEXPORT for FactorySim,
// DLLIMPORT for its dependents). The standalone MinGW/CMake test build
// (Tools/simtests) compiles the same headers without Unreal, so the macro falls
// back to nothing there.
#pragma once

#ifndef FACTORYSIM_API
#define FACTORYSIM_API
#endif
