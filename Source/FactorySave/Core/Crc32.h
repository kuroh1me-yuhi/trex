// world - CRC-32（IEEE 802.3，反射多项式 0xEDB88320）与增量计算（S4）。
//
// 用途：
//   - 文件头 CRC：保护 magic/version/seed/tick 等定长字段；
//   - 每个数据块的 CRC：保护**落盘字节**（压缩后），读档先校验再解压。
//
// 校验和不是加密，只用于损坏检测；标准测试向量 "123456789" → 0xCBF43926。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace World::Save
{

inline constexpr std::uint32_t Crc32Polynomial = 0xEDB88320u;

namespace Crc32Detail
{

constexpr std::array<std::uint32_t, 256> MakeTable() noexcept
{
    std::array<std::uint32_t, 256> Table{};
    for (std::uint32_t Index = 0; Index < 256; ++Index)
    {
        std::uint32_t Value = Index;
        for (int Bit = 0; Bit < 8; ++Bit)
        {
            Value = (Value & 1u) != 0u ? (Crc32Polynomial ^ (Value >> 1)) : (Value >> 1);
        }
        Table[Index] = Value;
    }
    return Table;
}

inline constexpr std::array<std::uint32_t, 256> Table = MakeTable();

} // namespace Crc32Detail

/// 增量 CRC-32。构造时是标准初始值 0xFFFFFFFF；Finalize 做最终 XOR。
class Crc32
{
public:
    constexpr Crc32() noexcept = default;

    constexpr void Reset() noexcept
    {
        State = 0xFFFFFFFFu;
    }

    constexpr void UpdateByte(std::uint8_t Byte) noexcept
    {
        State = Crc32Detail::Table[(State ^ Byte) & 0xFFu] ^ (State >> 8);
    }

    constexpr void Update(std::span<const std::uint8_t> Bytes) noexcept
    {
        for (const std::uint8_t Byte : Bytes)
        {
            UpdateByte(Byte);
        }
    }

    void Update(const void* Data, std::size_t Size) noexcept
    {
        const auto* Bytes = static_cast<const std::uint8_t*>(Data);
        for (std::size_t Index = 0; Index < Size; ++Index)
        {
            UpdateByte(Bytes[Index]);
        }
    }

    [[nodiscard]] constexpr std::uint32_t Finalize() const noexcept
    {
        return State ^ 0xFFFFFFFFu;
    }

    /// 一次性计算便捷函数；空输入返回 0。
    static std::uint32_t Compute(std::span<const std::uint8_t> Bytes) noexcept
    {
        Crc32 Hasher;
        Hasher.Update(Bytes);
        return Hasher.Finalize();
    }

private:
    std::uint32_t State = 0xFFFFFFFFu;
};

} // namespace World::Save
