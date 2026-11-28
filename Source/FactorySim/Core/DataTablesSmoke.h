// world - S1 数据表冒烟检查（引擎无关）。
//
// DataTables.h 由 Tools/gen_data_header.py 生成。本单元在编译期验证生成头可用，
// 并在运行时检查表内自洽性：Id 与下标一致、引用能解析、解锁覆盖完整、传送带分档。
// 数据本身的权威校验在 Tools/validate_data.py；这里防的是「生成器/手改头文件」出错。
#pragma once

#include <cstdint>
#include <string_view>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Data
{

struct DataTablesSmokeResult
{
    bool bOk = false;
    std::uint32_t ErrorCount = 0;
    std::string_view FirstError;

    std::uint32_t ItemCount = 0;
    std::uint32_t MachineCount = 0;
    std::uint32_t RecipeCount = 0;
    std::uint32_t TechCount = 0;
};

/// 检查生成的 constexpr 表是否自洽；不抛异常、不分配内存。
FACTORYSIM_API DataTablesSmokeResult RunDataTablesSmoke();

} // namespace World::Data
