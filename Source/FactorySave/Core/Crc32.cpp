// world - CRC-32 编译期自检（实现见 Crc32.h，表格是 constexpr）。
#include "FactorySave/Core/Crc32.h"

namespace World::Save
{

static_assert(Crc32Detail::Table[0] == 0x00000000u);
static_assert(Crc32Detail::Table[1] == 0x77073096u);
static_assert(Crc32Detail::Table[255] == 0x2D02EF8Du);

// 标准 CRC-32 测试向量由 tests/save_test.cpp 在运行期再验证一次
// （"123456789" -> 0xCBF43926），这里只保证 constexpr 表本身正确。

} // namespace World::Save
