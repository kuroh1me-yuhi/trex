// world - 字节流 RLE 编解码（S4）。
//
// 用途：压缩存档块负载（机器/传送带/区块/玩家记录）。格式是 PackBits 风格：
//   control 0x00..0x7F : 后面跟 (control + 1) 个原样字节（1..128）
//   control 0x80..0xFF : 后面跟 1 个字节，重复 ((control & 0x7F) + 3) 次（3..130）
// 解码要求输入被恰好消费、输出长度恰好等于调用者给出的 ExpectedSize，
// 防止坏文件把内存撑爆或悄悄截断。
//
// 区块地形不用本编解码器：S2 的 TileDiff 已有自己的 4096 值 RLE，S4 直接复用。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace World::Save
{

inline constexpr std::size_t RleMaxLiteral = 128;
inline constexpr std::size_t RleMinRepeat = 3;
inline constexpr std::size_t RleMaxRepeat = 130;

class RleCodec
{
public:
    /// 编码；空输入返回空字节流。最坏情况（全不重复）会膨胀到约 1 + n/128 + n。
    static std::vector<std::uint8_t> Encode(std::span<const std::uint8_t> Input);

    /// 解码并严格要求恰好产出 ExpectedSize 字节；失败时不修改 Out，并写英文错误说明。
    static bool Decode(std::span<const std::uint8_t> Encoded,
                       std::size_t ExpectedSize,
                       std::vector<std::uint8_t>& Out,
                       std::string* OutError = nullptr);
};

} // namespace World::Save
