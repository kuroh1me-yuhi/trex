// FactorySaveApi.h - export macro for the engine-independent save core.
//
// The save core is compiled into the FactorySave module (a separate DLL in
// modular builds). Symbols used from another module (FactoryGame, FactoryTools)
// must be exported, otherwise MSVC reports LNK2019 across module DLLs. UBT
// defines FACTORYSAVE_API automatically; the standalone MinGW/CMake test build
// (Tools/simtests) compiles the same headers without Unreal, so the macro falls
// back to nothing there.
#pragma once

#ifndef FACTORYSAVE_API
#define FACTORYSAVE_API
#endif
